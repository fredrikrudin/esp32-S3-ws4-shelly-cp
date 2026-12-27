// esp32-S3-ws4-shelly-cp v0.3.0
/* WiFi, the clock, and finding Shelly devices on the network.

   One network task does everything that can block: joining, mDNS searches and
   asking a device what it is. The UI starts a job and polls for its result. */
#include "app.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <time.h>

static TaskHandle_t net_task = NULL;
static SemaphoreHandle_t net_mtx = NULL;
static volatile bool want_reconnect = false;
static volatile uint8_t last_reason = 0;
static char status_txt[64] = "WiFi not set up";

/* search and probe jobs */
static volatile bool want_search = false, searching = false;
static volatile bool want_probe = false, probing = false;
static char probe_host[40];
static char probe_pass[33];
static FoundWifi found[MAX_FOUND];
static int found_n = 0;
static FoundWifi probe_res;
static bool probe_ok = false;

static void set_status(const char *s) {
  xSemaphoreTake(net_mtx, portMAX_DELAY);
  strlcpy(status_txt, s, sizeof(status_txt));
  xSemaphoreGive(net_mtx);
}

const char *net_status_text() {
  static char copy[64];
  if (!net_mtx) return status_txt;
  xSemaphoreTake(net_mtx, portMAX_DELAY);
  strlcpy(copy, status_txt, sizeof(copy));
  xSemaphoreGive(net_mtx);
  return copy;
}

bool net_connected() {
  return WiFi.status() == WL_CONNECTED;
}

bool net_time_ok() {
  return time(NULL) > 1700000000;  // after 2023: NTP has answered
}

void net_reconnect() {
  want_reconnect = true;
  if (net_task) xTaskNotifyGive(net_task);
}

/* The disconnect reason, in words (the most common ones) */
static const char *reason_text(uint8_t r) {
  switch (r) {
    case WIFI_REASON_NO_AP_FOUND: return TR("Network not found");
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return TR("Wrong password?");
    case WIFI_REASON_ASSOC_FAIL: return TR("Network refused the connection");
    case WIFI_REASON_BEACON_TIMEOUT: return TR("Signal lost");
    default: return TR("Not connected");
  }
}

static void on_event(arduino_event_id_t ev, arduino_event_info_t info) {
  if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) last_reason = info.wifi_sta_disconnected.reason;
  if (ev == ARDUINO_EVENT_WIFI_STA_GOT_IP) last_reason = 0;
}

/* ---------- asking a device what it is ----------
   GET /shelly answers on every Shelly. Gen2 and later include "gen":2 (or 3, 4);
   Gen1 has no "gen" but a "type" such as "SHSW-1". */
#define PROBE_CAP 8192  // a Pro 4PM's full status is several kB
static char *probe_buf = NULL;  // PSRAM

static const char *jfind(const char *buf, const char *key) {
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(buf, pat);
  if (!p) return NULL;
  p += strlen(pat);
  while (*p == ' ') p++;
  return p;
}

static void jstr(const char *buf, const char *key, char *out, size_t n) {
  out[0] = 0;
  const char *p = jfind(buf, key);
  if (!p || *p != '"') return;
  p++;
  size_t k = 0;
  while (p[k] && p[k] != '"' && k + 1 < n) {
    out[k] = p[k];
    k++;
  }
  out[k] = 0;
}

static bool probe(const char *host, FoundWifi *f, const char *pass = "") {
  memset(f, 0, sizeof(*f));
  strlcpy(f->host, host, sizeof(f->host));
  int code = http_get(host, "/shelly", probe_buf, PROBE_CAP, 2500);
  if (code != 200) return false;
  const char *g = jfind(probe_buf, "gen");
  f->gen = g ? (uint8_t)atoi(g) : 1;
  if (f->gen < 1) f->gen = 1;
  if (f->gen >= 2) {
    jstr(probe_buf, "id", f->name, sizeof(f->name));
    jstr(probe_buf, "app", f->model, sizeof(f->model));
    const char *a = jfind(probe_buf, "auth_en");
    f->auth = a && !strncmp(a, "true", 4);
  } else {
    jstr(probe_buf, "type", f->model, sizeof(f->model));
    const char *a = jfind(probe_buf, "auth");
    f->auth = a && !strncmp(a, "true", 4);
  }
  if (!f->name[0]) strlcpy(f->name, f->model[0] ? f->model : host, sizeof(f->name));
  if (f->auth && !pass[0]) return true;  // the rest needs the password

  /* how many switch outputs: Gen2+ lists "switch:0", "switch:1" ... in its status;
     Gen1 has a "relays" array in /status */
  if (f->gen >= 2) {
    if ((code = http_get(host, "/rpc/Shelly.GetStatus", probe_buf, PROBE_CAP, 3000, pass, f->gen)) == 200) {
      char key[16];
      for (int k = 0; k < 8; k++) {
        snprintf(key, sizeof(key), "\"switch:%d\"", k);
        if (strstr(probe_buf, key)) f->outputs = k + 1;
      }
      /* temperature sensors: "temperature:100" ... "temperature:104" on an Add-on */
      for (int id = 100; id <= 104 && f->temps < 5; id++) {
        snprintf(key, sizeof(key), "\"temperature:%d\"", id);
        if (strstr(probe_buf, key)) f->temp_ids[f->temps++] = id;
      }
    }
  } else {
    if ((code = http_get(host, "/status", probe_buf, PROBE_CAP, 3000, pass, f->gen)) == 200) {
      const char *r = strstr(probe_buf, "\"relays\":[");
      if (r) {
        const char *end = strchr(r, ']');
        for (const char *p = r; p && end && p < end; p = strstr(p + 1, "\"ison\""))
          if (p != r) f->outputs++;
      }
    }
  }
  f->pass_wrong = f->auth && code == 401;
  return true;
}

/* mDNS: Gen2 and later announce _shelly._tcp; Gen1 only _http._tcp with a host
   name starting "shelly". Both are asked; the same address is kept once. */
static void add_found(const char *ip, const char *hostname) {
  for (int i = 0; i < found_n; i++)
    if (!strcmp(found[i].host, ip)) return;
  if (found_n >= MAX_FOUND) return;
  FoundWifi f;
  if (!probe(ip, &f)) {
    logf("mDNS: %s (%s) didn't answer as a Shelly", hostname, ip);
    return;
  }
  if (!f.name[0]) strlcpy(f.name, hostname, sizeof(f.name));
  xSemaphoreTake(net_mtx, portMAX_DELAY);
  found[found_n++] = f;
  xSemaphoreGive(net_mtx);
  logf("Found %s (%s, Gen%u, %u output(s), %u temperature sensor(s)%s)", f.name, ip, f.gen, f.outputs, f.temps, f.auth ? ", password" : "");
}

static void do_search() {
  xSemaphoreTake(net_mtx, portMAX_DELAY);
  found_n = 0;
  xSemaphoreGive(net_mtx);
  if (!net_connected()) return;
  int n = MDNS.queryService("shelly", "tcp");
  for (int i = 0; i < n; i++) add_found(MDNS.address(i).toString().c_str(), MDNS.hostname(i).c_str());
  n = MDNS.queryService("http", "tcp");
  for (int i = 0; i < n; i++) {
    String h = MDNS.hostname(i);
    if (h.length() >= 6 && !strncasecmp(h.c_str(), "shelly", 6)) add_found(MDNS.address(i).toString().c_str(), h.c_str());
  }
  logf("mDNS search done: %d Shelly device(s)", found_n);
}

void net_search_start() {
  if (searching) return;
  searching = true;  // at once, so the UI sees "searching" before the task wakes
  want_search = true;
  if (net_task) xTaskNotifyGive(net_task);
}

bool net_search_running() {
  return searching;
}

int net_search_results(FoundWifi *out, int max) {
  xSemaphoreTake(net_mtx, portMAX_DELAY);
  int n = found_n < max ? found_n : max;
  memcpy(out, found, n * sizeof(FoundWifi));
  xSemaphoreGive(net_mtx);
  return n;
}

void net_probe_start(const char *host, const char *pass) {
  strlcpy(probe_pass, pass ? pass : "", sizeof(probe_pass));
  if (probing) return;
  strlcpy(probe_host, host, sizeof(probe_host));
  probing = true;
  want_probe = true;
  if (net_task) xTaskNotifyGive(net_task);
}

bool net_probe_running() {
  return probing;
}

bool net_probe_result(FoundWifi *out) {
  xSemaphoreTake(net_mtx, portMAX_DELAY);
  *out = probe_res;
  bool ok = probe_ok;
  xSemaphoreGive(net_mtx);
  return ok;
}

/* ---------- the network task ---------- */
static void join() {
  if (!settings.ssid[0]) {
    set_status(TR("WiFi not set up"));
    WiFi.disconnect();
    return;
  }
  WiFi.disconnect();
  vTaskDelay(pdMS_TO_TICKS(100));
  WiFi.begin(settings.ssid, settings.pass);
  set_status(TR("Connecting..."));
  logf("WiFi: joining \"%s\"", settings.ssid);
}

static void task_fn(void *) {
  WiFi.onEvent(on_event);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("shelly-dash");  // GUESS: the board's name on the network
  WiFi.setSleep(true);  // modem sleep on: required next to Bluetooth (BOARD_NOTES)
  WiFi.setAutoReconnect(true);
  join();
  bool was = false, mdns_on = false;
  uint32_t lost_at = 0;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    if (want_reconnect) {
      want_reconnect = false;
      join();
    }
    bool now = net_connected();
    if (now && !was) {
      char b[64];
      snprintf(b, sizeof(b), TR("Connected (%s)"), WiFi.localIP().toString().c_str());
      set_status(b);
      logf("WiFi: %s, RSSI %d", b, WiFi.RSSI());
      configTzTime(settings.tz, "pool.ntp.org", "time.google.com");
      if (mdns_on) MDNS.end();
      mdns_on = MDNS.begin("shelly-dash");
      dev_refresh(-1);  // read every WiFi device now that we can
    } else if (!now && was) {
      lost_at = millis();
      log_fault("WiFi lost (%u)", last_reason);
    }
    if (!now && settings.ssid[0]) {
      if (last_reason) set_status(reason_text(last_reason));
      /* auto-reconnect covers most cases; a full restart of the join every
         30 s covers the rest (router restarted, channel changed) */
      if (lost_at && millis() - lost_at > 30000) {
        lost_at = millis();
        join();
      } else if (!lost_at) lost_at = millis();
    }
    was = now;

    if (want_search) {
      want_search = false;
      do_search();
      searching = false;
    }
    if (want_probe) {
      want_probe = false;
      FoundWifi f;
      bool ok = net_connected() && probe(probe_host, &f, probe_pass);
      xSemaphoreTake(net_mtx, portMAX_DELAY);
      probe_res = f;
      probe_ok = ok;
      xSemaphoreGive(net_mtx);
      probing = false;
      logf("Probe %s: %s", probe_host, ok ? "a Shelly" : "no Shelly answered");
    }
  }
}

void net_start() {
  net_mtx = xSemaphoreCreateMutex();
  probe_buf = (char *)heap_caps_malloc(PROBE_CAP, MALLOC_CAP_SPIRAM);
  if (!probe_buf) probe_buf = (char *)malloc(PROBE_CAP);
  xTaskCreatePinnedToCore(task_fn, "net", 6144, NULL, 1, &net_task, 0);
  /* WiFi must take its DMA buffers before Bluetooth starts (BOARD_NOTES), so
     wait here until the driver is up */
  for (int i = 0; i < 50 && WiFi.getMode() == WIFI_OFF; i++) delay(100);
}

/* A WiFi scan for the Settings list. Blocks for 2-3 s (called from the UI with a
   "Searching..." label already drawn). */
int net_scan_networks(char names[][33], int8_t *rssi, int max) {
  int n = WiFi.scanNetworks(false, false);
  int k = 0;
  for (int i = 0; i < n && k < max; i++) {
    String s = WiFi.SSID(i);
    if (!s.length()) continue;
    bool dup = false;
    for (int j = 0; j < k; j++)
      if (!strcmp(names[j], s.c_str())) dup = true;  // the same network on several access points
    if (dup) continue;
    strlcpy(names[k], s.c_str(), 33);
    rssi[k] = WiFi.RSSI(i);
    k++;
  }
  WiFi.scanDelete();
  return k;
}
