// esp32-S3-ws4-shelly-cp v0.3.0
/* Shelly devices over WiFi: plain HTTP on the local network, no cloud.

   Gen2 and later (Plus, Pro, Gen3, Gen4), JSON-RPC over HTTP GET:
     /rpc/Switch.Set?id=N&on=true|false     -> {"was_on":false}
     /rpc/Switch.GetStatus?id=N             -> {"output":true,"apower":12.3,"voltage":231.2,"current":0.07,...}
   Gen1 (Shelly 1, 1PM, 2.5, Plug S ...):
     /relay/N?turn=on|off                   -> {"ison":true,...}
     /status                                -> {"relays":[{"ison":..}], "meters":[{"power":..}], ...}

   A device with a password answers 401: Gen2 and later get SHA-256 digest
   authentication (auth.cpp), Gen1 basic authentication, both as user admin.

   Reads are cheap (one short request, ~20-80 ms on a home network), so WiFi
   devices are read every few seconds while the screen is lit. */
#include "app.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include "esp_random.h"

#define RX_CAP 4096

static char *rx = NULL;  // PSRAM; this task only
static TaskHandle_t task = NULL;

/* One GET. ch (may be null): answer this challenge. The 401's challenge, if any,
   comes back in got. */
static int get_once(const char *host, const char *path, char *buf, size_t cap, uint16_t timeout_ms,
                    const char *pass, uint8_t gen, DigestChallenge *ch, DigestChallenge *got) {
  buf[0] = 0;
  if (got) got->valid = false;
  char url[160];
  snprintf(url, sizeof(url), "http://%s%s", host, path);
  HTTPClient http;
  http.setConnectTimeout(timeout_ms);
  http.setTimeout(timeout_ms);
  http.setReuse(false);
  if (!http.begin(url)) return -101;
  if (pass && pass[0] && gen < 2) http.setAuthorization("admin", pass);  // Gen1: basic
  if (ch && ch->valid) {
    char ha2in[160], hdr[480];
    snprintf(ha2in, sizeof(ha2in), "GET:%s", path);
    DigestAnswer a;
    digest_answer(pass, *ch, ha2in, a);
    snprintf(hdr, sizeof(hdr),
             "Digest username=\"admin\", realm=\"%s\", nonce=\"%s\", uri=\"%s\", algorithm=SHA-256, "
             "response=\"%s\", qop=auth, nc=%s, cnonce=\"%s\"",
             ch->realm, ch->nonce, path, a.response, a.nc, a.cnonce);
    http.addHeader("Authorization", hdr);
  }
  const char *want_hdr[] = { "WWW-Authenticate" };
  http.collectHeaders(want_hdr, 1);
  int code = http.GET();
  if (code == 401 && got) digest_parse(http.header("WWW-Authenticate").c_str(), *got);
  if (code > 0) {
    /* read straight into the buffer: no String, nothing large in internal RAM */
    WiFiClient *s = http.getStreamPtr();
    int want = http.getSize();  // -1 when the device doesn't say (chunked)
    size_t got_n = 0;
    uint32_t t0 = millis();
    while (s && got_n + 1 < cap && (want < 0 || (int)got_n < want) && millis() - t0 < timeout_ms) {
      int av = s->available();
      if (av <= 0) {
        if (!http.connected()) break;
        delay(2);
        continue;
      }
      if ((size_t)av > cap - 1 - got_n) av = cap - 1 - got_n;
      got_n += s->readBytes(buf + got_n, av);
    }
    buf[got_n] = 0;
  }
  http.end();
  return code;
}

int http_get(const char *host, const char *path, char *buf, size_t cap, uint16_t timeout_ms, const char *pass, uint8_t gen) {
  buf[0] = 0;
  if (!net_connected()) return -100;
  bool digest = pass && pass[0] && gen >= 2;
  DigestChallenge ch, got;
  bool have = digest && auth_cache_get(host, ch);
  int code = get_once(host, path, buf, cap, timeout_ms, pass, gen, have ? &ch : nullptr, digest ? &got : nullptr);
  if (have) auth_cache_put(host, ch);  // nc moved on
  /* 401 with a challenge: no answer was sent yet, or the nonce had run out.
     Answer the new one, once; a second 401 means the password is wrong. */
  if (code == 401 && digest && got.valid) {
    code = get_once(host, path, buf, cap, timeout_ms, pass, gen, &got, nullptr);
    auth_cache_put(host, got);
  }
  return code;
}

/* ---------- reading answers ---------- */
static const char *jval(const char *from, const char *key) {
  char pat[24];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(from, pat);
  if (!p) return NULL;
  p += strlen(pat);
  while (*p == ' ') p++;
  return p;
}

static float jnum(const char *from, const char *key) {
  const char *p = jval(from, key);
  if (!p || !(isdigit((unsigned char)*p) || *p == '-')) return NAN;
  return strtof(p, NULL);
}

static bool jbool(const char *from, const char *key, bool *out) {
  const char *p = jval(from, key);
  if (!p) return false;
  if (!strncmp(p, "true", 4)) *out = true;
  else if (!strncmp(p, "false", 5)) *out = false;
  else return false;
  return true;
}

/* the n-th element of a JSON array of objects ("relays":[{..},{..}]) */
static const char *array_item(const char *from, const char *key, int n) {
  char pat[24];
  snprintf(pat, sizeof(pat), "\"%s\":[", key);
  const char *p = strstr(from, pat);
  if (!p) return NULL;
  p += strlen(pat);
  for (int k = 0; p && *p; k++) {
    while (*p && *p != '{') p++;
    if (!*p) return NULL;
    if (k == n) return p;
    int depth = 0;  // skip this object
    for (; *p; p++) {
      if (*p == '{') depth++;
      else if (*p == '}' && --depth == 0) {
        p++;
        break;
      }
    }
  }
  return NULL;
}

static const char *code_text(int code, bool has_pass) {
  static char b[40];
  if (code == 401) return has_pass ? TR("Wrong password") : TR("Password protected: enter it under Edit");
  if (code == 404) return TR("No such output on this device");
  if (code == -100) return TR("WiFi not connected");
  if (code < 0) return TR("Not reachable");
  snprintf(b, sizeof(b), TR("Device answered %d"), code);
  return b;
}

/* ---------- one device: switch (set 0/1) and/or read ---------- */
static void do_device(int i, int set) {
  DevCfg c;
  cfg_lock();
  c = dev_cfg[i];
  cfg_unlock();
  if (!c.used || c.transport != TR_WIFI) return;

  dev_note_busy(i, true);
  char path[80];
  int code;
  bool on = false;
  float p = NAN, v = NAN, a = NAN, t = NAN, e = NAN;
  const char *why = NULL;

  if (c.kind == KIND_TEMP) {
    /* a temperature sensor (Add-on on a Plus or Pro): Temperature.GetStatus,
       {"id":100,"tC":21.4,"tF":70.5}; tC is null when the sensor can't be read */
    snprintf(path, sizeof(path), "/rpc/Temperature.GetStatus?id=%u", c.channel);
    code = http_get(c.host, path, rx, RX_CAP, 3000, c.pass, c.gen);
    if (code != 200) why = code == 404 || code == 500 ? TR("No such sensor on this device") : code_text(code, c.pass[0]);
    else if (isnan(t = jnum(rx, "tC"))) why = TR("Sensor not reading");
  } else if (c.gen >= 2) {
    if (set >= 0) {
      snprintf(path, sizeof(path), "/rpc/Switch.Set?id=%u&on=%s", c.channel, set ? "true" : "false");
      code = http_get(c.host, path, rx, RX_CAP, 3000, c.pass, c.gen);
      if (code != 200) why = code_text(code, c.pass[0]);
      else logf("%s switched %s", c.name, set ? "on" : "off");
    }
    if (!why) {
      snprintf(path, sizeof(path), "/rpc/Switch.GetStatus?id=%u", c.channel);
      code = http_get(c.host, path, rx, RX_CAP, 3000, c.pass, c.gen);
      if (code != 200) why = code_text(code, c.pass[0]);
      else if (!jbool(rx, "output", &on)) why = TR("No switch in the answer");
      else {
        p = jnum(rx, "apower");
        v = jnum(rx, "voltage");
        a = jnum(rx, "current");
        t = jnum(rx, "tC");     // "temperature":{"tC":53.3,...}: the device's own
        e = jnum(rx, "total");  // "aenergy":{"total":11.679,...}, Wh (comes before ret_aenergy)
      }
    }
  } else {
    if (set >= 0) {
      snprintf(path, sizeof(path), "/relay/%u?turn=%s", c.channel, set ? "on" : "off");
      code = http_get(c.host, path, rx, RX_CAP, 3000, c.pass, c.gen);
      if (code != 200) why = code_text(code, c.pass[0]);
      else logf("%s switched %s", c.name, set ? "on" : "off");
    }
    if (!why) {
      code = http_get(c.host, "/status", rx, RX_CAP, 3000, c.pass, c.gen);
      const char *r = code == 200 ? array_item(rx, "relays", c.channel) : NULL;
      if (code != 200) why = code_text(code, c.pass[0]);
      else if (!r || !jbool(r, "ison", &on)) why = TR("No such output on this device");
      else {
        /* GUESS: on 1PM / 2.5 / Plug S, meters[N] belongs to relay N */
        const char *m = array_item(rx, "meters", c.channel);
        if (m) p = jnum(m, "power");
        v = jnum(rx, "voltage");  // only some Gen1 devices report it
        t = jnum(rx, "temperature");  // GUESS: Gen1 1PM/2.5 report the device's own at the top level
        if (m) e = jnum(m, "total") / 60.0f;  // Gen1 counts watt-minutes
      }
    }
  }
  dev_note_busy(i, false);
  if (why) dev_note_fail(i, why);
  else {
    dev_note_extra(i, t, e);
    dev_note_ok(i, on, p, v, a);
  }
}

static void task_fn(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));  // woken at once by a tap
    int i, set;
    if (!net_connected()) {
      /* nothing waits for WiFi: a tap made now must not switch minutes later */
      while (dev_take_request(TR_WIFI, &i, &set)) dev_note_fail(i, TR("WiFi not connected"));
      continue;
    }
    /* everything due now, switches first, then back to waiting */
    for (int guard = 0; guard < MAX_DEV * 2 && dev_take_request(TR_WIFI, &i, &set); guard++) do_device(i, set);
  }
}

void http_start() {
  rx = (char *)heap_caps_malloc(RX_CAP, MALLOC_CAP_SPIRAM);
  if (!rx) rx = (char *)malloc(RX_CAP);
  xTaskCreatePinnedToCore(task_fn, "shelly-wifi", 6144, NULL, 1, &task, 0);
  dev_register_worker(TR_WIFI, task);
}
