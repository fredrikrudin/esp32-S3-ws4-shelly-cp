// esp32-S3-ws4-shelly-cp v0.3.0
/* Settings and the device list in flash (Preferences namespace "shdash"), and logging.

   Only the loop task writes here (the UI), so flash access stays single-threaded.
   Writes compare first, so tapping around in Settings doesn't wear the flash. */
#include "app.h"
#include <stdarg.h>

Settings settings;
DevCfg dev_cfg[MAX_DEV];
bool log_verbose = true;  // GUESS: on for the first versions, while things are being tried out

static SemaphoreHandle_t cfg_mtx = NULL;
void cfg_lock() {
  if (!cfg_mtx) cfg_mtx = xSemaphoreCreateRecursiveMutex();
  xSemaphoreTakeRecursive(cfg_mtx, portMAX_DELAY);
}
void cfg_unlock() {
  xSemaphoreGiveRecursive(cfg_mtx);
}

/* ---------- logging ---------- */
static void vlog(bool fault, const char *fmt, va_list ap) {
  if (!fault && !log_verbose) return;
  char b[200];
  vsnprintf(b, sizeof(b), fmt, ap);
  size_t n = strlen(b);
  while (n && b[n - 1] == '\n') b[--n] = 0;  // one line each, whatever the caller wrote
  /* Serial.print blocks for a moment when nothing reads the port; that is why
     this can be switched off (log_verbose) */
  USBSerial.printf("[%7lu] %s%s\n", (unsigned long)(millis() / 1000), fault ? "! " : "", b);
}

void logf(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vlog(false, fmt, ap);
  va_end(ap);
}

void log_fault(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vlog(true, fmt, ap);
  va_end(ap);
}

/* ---------- flash ---------- */
static const char *NS = "shdash";
static const char *KEY_DEV = "dev3";  // version the key when DevCfg changes, or old lists are dropped

/* 0.2.0's button (no password), carried over to "dev3" once */
struct DevCfgV2 {
  bool used;
  uint8_t transport, gen, channel, kind, icon, addr_type;
  char name[24], host[40], mac[18];
};

static void defaults() {
  memset(&settings, 0, sizeof(settings));
  /* GUESS: Swedish time (CET/CEST). Changeable later in Settings when there is a field for it. */
  strlcpy(settings.tz, "CET-1CEST,M3.5.0,M10.5.0/3", sizeof(settings.tz));
  settings.bright = 80;
  settings.dim_bright = 5;
  settings.dim_after_s = 120;
  settings.poll_wifi_s = 5;
  settings.poll_ble_s = 60;
  settings.confirm_off_all = true;
}

void cfg_load() {
  defaults();
  Preferences p;
  if (!p.begin(NS, true)) {  // first start: nothing saved yet
    logf("Settings: none saved yet, using defaults");
    return;
  }
  p.getString("ssid", settings.ssid, sizeof(settings.ssid));
  p.getString("pass", settings.pass, sizeof(settings.pass));
  if (p.isKey("tz")) p.getString("tz", settings.tz, sizeof(settings.tz));
  settings.bright = p.getUChar("bright", settings.bright);
  settings.dim_bright = p.getUChar("dimbr", settings.dim_bright);
  settings.dim_after_s = p.getUShort("dimafter", settings.dim_after_s);
  settings.poll_wifi_s = p.getUShort("pollw", settings.poll_wifi_s);
  settings.poll_ble_s = p.getUShort("pollb", settings.poll_ble_s);
  settings.confirm_off_all = p.getBool("confoff", settings.confirm_off_all);
  log_verbose = p.getBool("verbose", log_verbose);

  cfg_lock();
  memset(dev_cfg, 0, sizeof(dev_cfg));
  bool migrated = false;
  if (p.getBytesLength(KEY_DEV) == sizeof(dev_cfg)) p.getBytes(KEY_DEV, dev_cfg, sizeof(dev_cfg));
  else if (p.getBytesLength("dev2") == sizeof(DevCfgV2) * MAX_DEV) {
    static DevCfgV2 old[MAX_DEV];
    p.getBytes("dev2", old, sizeof(old));
    for (int i = 0; i < MAX_DEV; i++) {
      DevCfg &d = dev_cfg[i];
      d.used = old[i].used;
      d.transport = old[i].transport;
      d.gen = old[i].gen;
      d.channel = old[i].channel;
      d.kind = old[i].kind;
      d.icon = old[i].icon;
      d.addr_type = old[i].addr_type;
      memcpy(d.name, old[i].name, sizeof(d.name));
      memcpy(d.host, old[i].host, sizeof(d.host));
      memcpy(d.mac, old[i].mac, sizeof(d.mac));
    }
    migrated = true;
  }
  for (auto &d : dev_cfg) {  // never trust what comes back from flash to be terminated
    d.name[sizeof(d.name) - 1] = 0;
    d.host[sizeof(d.host) - 1] = 0;
    d.mac[sizeof(d.mac) - 1] = 0;
    d.pass[sizeof(d.pass) - 1] = 0;
    if (d.icon >= ICON_COUNT) d.icon = ICON_POWER;
  }
  cfg_unlock();
  p.end();
  if (migrated) {
    logf("Buttons from 0.2.0 carried over");
    cfg_save_devices();
  }
  logf("Settings loaded: WiFi \"%s\", %d device(s)", settings.ssid, dev_count());
}

static void put_str(Preferences &p, const char *k, const char *v) {
  if (p.getString(k, "") != v) p.putString(k, v);
}

void cfg_save_settings() {
  Preferences p;
  p.begin(NS, false);
  put_str(p, "ssid", settings.ssid);
  put_str(p, "pass", settings.pass);
  put_str(p, "tz", settings.tz);
  if (p.getUChar("bright", 255) != settings.bright) p.putUChar("bright", settings.bright);
  if (p.getUChar("dimbr", 255) != settings.dim_bright) p.putUChar("dimbr", settings.dim_bright);
  if (p.getUShort("dimafter", 65535) != settings.dim_after_s) p.putUShort("dimafter", settings.dim_after_s);
  if (p.getUShort("pollw", 65535) != settings.poll_wifi_s) p.putUShort("pollw", settings.poll_wifi_s);
  if (p.getUShort("pollb", 65535) != settings.poll_ble_s) p.putUShort("pollb", settings.poll_ble_s);
  if (!p.isKey("confoff") || p.getBool("confoff") != settings.confirm_off_all) p.putBool("confoff", settings.confirm_off_all);
  if (!p.isKey("verbose") || p.getBool("verbose") != log_verbose) p.putBool("verbose", log_verbose);
  p.end();
}

void cfg_save_devices() {
  static DevCfg copy[MAX_DEV];  // static: 1.6 kB is too much for the loop task's stack
  cfg_lock();
  memcpy(copy, dev_cfg, sizeof(copy));
  cfg_unlock();
  Preferences p;
  p.begin(NS, false);
  static DevCfg old[MAX_DEV];
  if (p.getBytesLength(KEY_DEV) != sizeof(old) || p.getBytes(KEY_DEV, old, sizeof(old)) != sizeof(old) ||
      memcmp(old, copy, sizeof(old)))
    p.putBytes(KEY_DEV, copy, sizeof(copy));
  p.end();
  logf("Device list saved (%d)", dev_count());
}
