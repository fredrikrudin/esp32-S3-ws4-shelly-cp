// esp32-S3-ws4-shelly-cp v0.3.0
/* Shelly devices over Bluetooth (BLE RPC), and the Bluetooth search for Add device.

   Taken from esp32-s3-ws4-caravan-mini-shelly v1.1.0 (shelly.cpp and ble.cpp),
   where it was tested against real devices; see its comments for the history.
   What is different here: there are no sensors to listen to, so the radio is
   only scanning while the Add device screen is open, and the worker serves the
   dashboard's Bluetooth buttons through devices.cpp.

   Shelly Gen2+ devices take the same JSON-RPC calls over Bluetooth as over HTTP:
     service  5f6d4f53-5f52-5043-5f53-56435f49445f
     data     5f6d4f53-5f52-5043-5f64-6174615f5f5f   the JSON itself
     tx_ctl   5f6d4f53-5f52-5043-5f74-785f63746c5f   write: request length, 4 bytes big-endian
     rx_ctl   5f6d4f53-5f52-5043-5f72-785f63746c5f   read: answer length, 4 bytes big-endian
   The Shelly answers only on an encrypted link with a device it has paired with:
   the first time it must be in pairing mode (Shelly app: Bluetooth -> pair). */
#include "app.h"
#include <NimBLEDevice.h>

#if defined(CONFIG_BT_NIMBLE_MAX_BONDS)
#define BOND_SLOTS CONFIG_BT_NIMBLE_MAX_BONDS
#elif defined(MYNEWT_VAL_BLE_STORE_MAX_BONDS)
#define BOND_SLOTS MYNEWT_VAL_BLE_STORE_MAX_BONDS
#else
#define BOND_SLOTS 3
#endif
#if BOND_SLOTS < (MAX_BLE_DEV + 1)
#warning "Shelly over Bluetooth: NimBLE keeps fewer pairings than MAX_BLE_DEV + 1. Set CONFIG_BT_NIMBLE_MAX_BONDS 8 in NimBLE-Arduino's nimconfig.h (see README)."
#endif

#define CONNECT_MS 5000
#define RPC_MS 6000
#define STUCK_MS 30000
#define MIN_FREE 36000   // internal RAM needed to start a connection ...
#define MIN_BLOCK 16000  // ... and the largest free block
#define RX_CAP 2048

static const char *SH_SVC = "5f6d4f53-5f52-5043-5f53-56435f49445f";
static const char *SH_DATA = "5f6d4f53-5f52-5043-5f64-6174615f5f5f";
static const char *SH_TX = "5f6d4f53-5f52-5043-5f74-785f63746c5f";
static const char *SH_RX = "5f6d4f53-5f52-5043-5f72-785f63746c5f";

static NimBLEClient *cl = nullptr;
static char *rx_buf = nullptr;
static TaskHandle_t task = NULL;
static SemaphoreHandle_t radio_mtx = NULL;  // a scan or a connection, never both
static volatile bool connecting = false;
static volatile bool started = false;

static volatile uint32_t busy_since = 0;
static const char *volatile busy_stage = "";
static volatile int8_t busy_dev = -1;

/* ---------- search (Add device) ---------- */
static volatile bool search_on = false;
static FoundBle seen[MAX_FOUND];
static portMUX_TYPE seen_mux = portMUX_INITIALIZER_UNLOCKED;

/* Shelly Gen2+ devices advertise a name such as "ShellyPlusPlugS-A1B2C3" and
   manufacturer data with Allterco's company id 0x0BA9. Shelly BLU sensors
   (SBBT-, SBDW- ...) can't be switched and are left out. */
static void note_seen(const NimBLEAdvertisedDevice *dev) {
  std::string name = dev->getName();
  bool by_name = name.size() >= 6 && !strncasecmp(name.c_str(), "Shelly", 6);
  bool by_id = false;
  if (dev->haveManufacturerData()) {
    std::string md = dev->getManufacturerData();
    by_id = md.size() >= 2 && (uint8_t)md[0] == 0xA9 && (uint8_t)md[1] == 0x0B;
  }
  if (!by_name && !by_id) return;
  if (!by_name && name.size()) return;  // another Allterco product with its own name (BLU)
  std::string a = dev->getAddress().toString();
  char nm[28];
  if (by_name) strlcpy(nm, name.c_str(), sizeof(nm));
  else snprintf(nm, sizeof(nm), "Shelly %s", a.c_str() + 9);
  uint32_t now = millis();
  portENTER_CRITICAL(&seen_mux);
  int slot = -1, oldest = 0;
  for (int i = 0; i < MAX_FOUND; i++) {
    if (!strcmp(seen[i].mac, a.c_str())) {
      slot = i;
      break;
    }
    if (!seen[i].mac[0]) {
      if (slot < 0) slot = i;
    } else if ((int32_t)(seen[i].last_seen - seen[oldest].last_seen) < 0) oldest = i;
  }
  if (slot < 0) slot = oldest;
  FoundBle &e = seen[slot];
  if (strcmp(e.mac, a.c_str()) || by_name) strlcpy(e.name, nm, sizeof(e.name));  // a real name beats "Shelly 12:34:56"
  strlcpy(e.mac, a.c_str(), sizeof(e.mac));
  e.addr_type = dev->getAddress().getType();
  e.rssi = dev->getRSSI();
  e.last_seen = now | 1;
  portEXIT_CRITICAL(&seen_mux);
}

class ScanCB : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *dev) override {
    note_seen(dev);
  }
};
static ScanCB scan_cb;

void ble_search(bool on) {
  if (on && !search_on) {
    portENTER_CRITICAL(&seen_mux);
    memset(seen, 0, sizeof(seen));
    portEXIT_CRITICAL(&seen_mux);
  }
  search_on = on;
  if (!on && started && NimBLEDevice::getScan()->isScanning()) NimBLEDevice::getScan()->stop();
}

int ble_search_results(FoundBle *out, int max) {
  int n = 0;
  uint32_t now = millis();
  portENTER_CRITICAL(&seen_mux);
  for (int i = 0; i < MAX_FOUND && n < max; i++)
    if (seen[i].mac[0] && now - seen[i].last_seen < 60000UL) out[n++] = seen[i];
  portEXIT_CRITICAL(&seen_mux);
  return n;
}

/* Active scan in short bursts while searching: NimBLE keeps every device that
   still owes a scan response until the scan ends, so a scan that never ends
   fills internal RAM (BOARD_NOTES). 3 s on, 2 s off. */
static void scan_service() {
  static uint32_t next = 0;
  if (!started || !search_on || connecting) return;
  NimBLEScan *scan = NimBLEDevice::getScan();
  if (scan->isScanning() || (int32_t)(millis() - next) < 0) return;
  if (xSemaphoreTake(radio_mtx, 0) != pdTRUE) return;  // a connection is starting
  if (!connecting) scan->start(3000, false, true);
  xSemaphoreGive(radio_mtx);
  next = millis() + 5000;
}

/* ---------- pairing slots ---------- */
int ble_bond_slots() {
  return BOND_SLOTS;
}

int ble_bonds_used() {
  return started ? NimBLEDevice::getNumBonds() : 0;
}

void ble_forget(const char *mac, uint8_t addr_type) {
  if (started) NimBLEDevice::deleteBond(NimBLEAddress(std::string(mac), addr_type));
}

/* ---------- RPC over GATT ---------- */
static inline uint32_t be32(const uint8_t *d) {
  return ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
}

static bool rpc_call(NimBLERemoteCharacteristic *data, NimBLERemoteCharacteristic *tx,
                     NimBLERemoteCharacteristic *rx, const char *json) {
  uint32_t n = strlen(json);
  uint8_t hdr[4] = { (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n };
  if (!tx->writeValue(hdr, 4, true)) return false;
  uint16_t mtu = cl->getMTU();
  uint32_t chunk = mtu > 23 ? mtu - 3 : 20;
  for (uint32_t off = 0; off < n; off += chunk) {
    uint32_t len = n - off < chunk ? n - off : chunk;
    if (!data->writeValue((const uint8_t *)json + off, len, true)) return false;
  }
  /* RX control reads 0 until the Shelly has the answer ready */
  uint32_t t0 = millis(), want = 0;
  while (!want && millis() - t0 < RPC_MS && cl->isConnected()) {
    vTaskDelay(pdMS_TO_TICKS(100));
    NimBLEAttValue v = rx->readValue();
    if (v.length() >= 4) want = be32(v.data());
  }
  if (!want || want >= RX_CAP) {
    if (want) log_fault("Bluetooth: answer of %u bytes is too long", (unsigned)want);
    return false;
  }
  uint32_t got = 0;
  while (got < want && millis() - t0 < RPC_MS && cl->isConnected()) {
    NimBLEAttValue v = data->readValue();
    if (!v.length()) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    uint32_t take = v.length();
    if (got + take > want) take = want - got;
    memcpy(rx_buf + got, v.data(), take);
    got += take;
  }
  rx_buf[got] = 0;
  return got == want;
}

static const char *json_val(const char *key) {
  char pat[24];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(rx_buf, pat);
  if (!p) return NULL;
  p += strlen(pat);
  while (*p == ' ') p++;
  return p;
}

static float json_num(const char *key) {
  const char *p = json_val(key);
  if (!p || !(isdigit((unsigned char)*p) || *p == '-')) return NAN;
  return strtof(p, NULL);
}

static bool cur_has_pass = false;  // the device being asked has a password set here

static const char *json_error(char *out, size_t n) {
  const char *e = strstr(rx_buf, "\"error\":");
  if (!e) return NULL;
  const char *code = strstr(e, "\"code\":");
  if (code && atoi(code + 7) == 401) {
    strlcpy(out, cur_has_pass ? TR("Wrong password") : TR("Password protected: enter it under Edit"), n);
    return out;
  }
  const char *m = strstr(e, "\"message\":\"");
  if (!m) {
    strlcpy(out, TR("Error answer"), n);
    return out;
  }
  m += 11;
  size_t k = 0;
  while (m[k] && m[k] != '"' && k + 1 < n) {
    out[k] = m[k];
    k++;
  }
  out[k] = 0;
  return out;
}

static bool pair_failed = false;

static bool open_link(const DevCfg &c, NimBLERemoteCharacteristic **data,
                      NimBLERemoteCharacteristic **tx, NimBLERemoteCharacteristic **rx) {
  pair_failed = false;
  NimBLEAddress addr(std::string(c.mac), c.addr_type);
  busy_stage = "connecting";
  if (!cl->connect(addr, true, false, true)) return false;
  busy_stage = "encrypting";
  bool secured = cl->secureConnection();
  if (!secured && NimBLEDevice::isBonded(addr)) {
    /* the board has a pairing the Shelly no longer has (reset, or its list
       cleared): forget it and pair afresh, which works in pairing mode */
    NimBLEDevice::deleteBond(addr);
    logf("Bluetooth: %s no longer knows this board; old pairing removed, pairing again", c.name);
    if (cl->isConnected()) secured = cl->secureConnection();
  }
  if (!secured) {
    pair_failed = true;
    return false;
  }
  busy_stage = "finding the RPC service";
  NimBLERemoteService *svc = cl->getService(SH_SVC);
  if (!svc) return false;
  *data = svc->getCharacteristic(SH_DATA);
  *tx = svc->getCharacteristic(SH_TX);
  *rx = svc->getCharacteristic(SH_RX);
  return *data && *tx && *rx;
}

/* the radio: stop a search burst and keep scans away until the connection is closed */
static bool take_radio() {
  connecting = true;
  if (xSemaphoreTake(radio_mtx, pdMS_TO_TICKS(2000)) != pdTRUE) {
    connecting = false;
    return false;
  }
  NimBLEScan *scan = NimBLEDevice::getScan();
  if (scan->isScanning()) scan->stop();
  xSemaphoreGive(radio_mtx);
  return true;
}

/* One RPC call, with the device's password when it has one: the answer to the
   last challenge goes with the request ("auth" object, ha2 of
   "dummy_method:dummy_uri"); a 401 with a new challenge is answered once more.
   false: the link failed. */
static bool rpc(const DevCfg &c, int id, const char *method, const char *params, NimBLERemoteCharacteristic *data,
                NimBLERemoteCharacteristic *tx, NimBLERemoteCharacteristic *rx) {
  static char req[480];
  cur_has_pass = c.pass[0];
  DigestChallenge ch;
  bool have = c.pass[0] && auth_cache_get(c.mac, ch);
  for (int attempt = 0; attempt < 2; attempt++) {
    int n = snprintf(req, sizeof(req), "{\"id\":%d,\"src\":\"shelly-dash\",\"method\":\"%s\",\"params\":%s", id, method, params);
    if (have) {
      DigestAnswer a;
      digest_answer(c.pass, ch, "dummy_method:dummy_uri", a);
      auth_cache_put(c.mac, ch);
      bool num = true;  // firmware before 2.0 has a numeric nonce, later a base64 string
      for (const char *p = ch.nonce; *p; p++)
        if (!isdigit((unsigned char)*p)) num = false;
      n += snprintf(req + n, sizeof(req) - n,
                    ",\"auth\":{\"realm\":\"%s\",\"username\":\"admin\",\"nonce\":%s%s%s,\"cnonce\":%s,\"nc\":\"%s\","
                    "\"response\":\"%s\",\"algorithm\":\"SHA-256\"}",
                    ch.realm, num ? "" : "\"", ch.nonce, num ? "" : "\"", a.cnonce, a.nc, a.response);
    }
    snprintf(req + n, sizeof(req) - n, "}");
    if (!rpc_call(data, tx, rx, req)) return false;
    if (!c.pass[0] || attempt) return true;
    const char *e = strstr(rx_buf, "\"error\":");
    if (!e || !strstr(e, "401")) return true;
    DigestChallenge got;
    if (!digest_parse(e, got)) return true;
    ch = got;
    have = true;
  }
  return true;
}

/* One button's request on an open link: switch (set 0/1) and/or read.
   Returns false when the link itself failed (the rest can't be asked either). */
static bool serve(int i, int set, NimBLERemoteCharacteristic *data, NimBLERemoteCharacteristic *tx,
                  NimBLERemoteCharacteristic *rx) {
  DevCfg c;
  cfg_lock();
  c = dev_cfg[i];
  cfg_unlock();
  dev_note_busy(i, true);
  busy_dev = i;
  const char *why = nullptr;
  char err[48], params[48];
  bool ok = true, link_ok = true;
  if (set >= 0 && c.kind == KIND_SWITCH) {
    busy_stage = "switching";
    snprintf(params, sizeof(params), "{\"id\":%u,\"on\":%s}", c.channel, set ? "true" : "false");
    ok = link_ok = rpc(c, 1, "Switch.Set", params, data, tx, rx);
    if (ok && json_error(err, sizeof(err))) {
      ok = false;
      why = err;
    } else if (!ok) why = TR("Switching failed");
    if (ok) logf("%s switched %s (Bluetooth)", c.name, set ? "on" : "off");
  }
  bool on = false;
  float p = NAN, v = NAN, a = NAN, t = NAN, e = NAN;
  if (ok) {
    busy_stage = "reading";
    snprintf(params, sizeof(params), "{\"id\":%u}", c.channel);
    ok = link_ok = rpc(c, 2, c.kind == KIND_TEMP ? "Temperature.GetStatus" : "Switch.GetStatus", params, data, tx, rx);
    if (!ok) why = TR("No answer over Bluetooth");
    else if (json_error(err, sizeof(err))) {
      ok = false;
      why = err;
    } else if (c.kind == KIND_TEMP) {
      if (isnan(t = json_num("tC"))) {
        ok = false;
        why = TR("Sensor not reading");
      }
    } else {
      const char *o = json_val("output");
      if (!o) {
        ok = false;
        why = TR("No switch in the answer");
      } else {
        on = !strncmp(o, "true", 4);
        p = json_num("apower");
        v = json_num("voltage");
        a = json_num("current");
        t = json_num("tC");     // the device's own temperature
        e = json_num("total");  // aenergy.total, Wh
      }
    }
  }
  dev_note_busy(i, false);
  if (ok) {
    dev_note_extra(i, t, e);
    dev_note_ok(i, on, p, v, a);
  } else dev_note_fail(i, why ? why : TR("Failed"));
  return link_ok;
}

/* One connection per Shelly: the request that was picked, then every other
   button on the same Shelly (a 2PM's or Pro 4PM's other outputs, Add-on
   sensors) in the same connection, instead of a connection each. */
static void do_device(int i, int set) {
  DevCfg c;
  cfg_lock();
  c = dev_cfg[i];
  cfg_unlock();
  if (!c.used || c.transport != TR_BLE) return;

  uint32_t fr = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  uint32_t blk = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  if (fr < MIN_FREE || blk < MIN_BLOCK) {
    dev_note_fail(i, TR("Waiting: memory low"));
    return;
  }
  if (!take_radio()) {
    dev_note_fail(i, TR("Bluetooth busy"));
    return;
  }
  dev_note_busy(i, true);
  busy_dev = i;
  busy_since = millis() | 1;

  NimBLERemoteCharacteristic *data = nullptr, *tx = nullptr, *rx = nullptr;
  bool ok = open_link(c, &data, &tx, &rx);
  uint32_t done = 1UL << i;
  if (!ok) {
    const char *why = pair_failed ? TR("Not paired: put the Shelly in pairing mode, then tap") : TR("No Bluetooth connection");
    dev_note_busy(i, false);
    dev_note_fail(i, why);
    int j, sj;
    while (dev_take_sibling(i, done, &j, &sj)) {  // the same goes for its other buttons
      done |= 1UL << j;
      dev_note_fail(j, why);
    }
  } else if (serve(i, set, data, tx, rx)) {
    int j, sj;
    while (cl->isConnected() && dev_take_sibling(i, done, &j, &sj)) {
      done |= 1UL << j;
      if (!serve(j, sj, data, tx, rx)) break;
    }
  }

  busy_stage = "disconnecting";
  if (cl->isConnected()) cl->disconnect();
  for (int k = 0; k < 20 && cl->isConnected(); k++) vTaskDelay(pdMS_TO_TICKS(25));
  cl->deleteServices();  // what was found stays in internal RAM until deleted
  busy_since = 0;
  busy_dev = -1;
  connecting = false;
}

static void task_fn(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    int i, set;
    if (!dev_take_request(TR_BLE, &i, &set)) continue;
    do_device(i, set);
    vTaskDelay(pdMS_TO_TICKS(300));  // let WiFi have the radio for a moment
    xTaskNotifyGive(task);           // and look again at once: more may be waiting
  }
}

void ble_watch() {
  scan_service();
  static uint32_t warned_for = 0;
  uint32_t since = busy_since;
  if (!since || (int32_t)(millis() - since) < STUCK_MS || warned_for == since) return;
  warned_for = since;
  log_fault("Bluetooth device %d: no progress for %d s (at: %s) - dropping the connection",
            busy_dev + 1, STUCK_MS / 1000, busy_stage);
  if (cl && cl->isConnected()) cl->disconnect();
}

/* Started at boot, after WiFi (WiFi needs its DMA buffers first). Costs about
   66 kB of internal RAM, so it is only started when a Bluetooth device has
   been added, or when the Bluetooth search is opened (ui_settings.cpp). */
void ble_start() {
  if (started) return;
  radio_mtx = xSemaphoreCreateMutex();
  rx_buf = (char *)heap_caps_malloc(RX_CAP, MALLOC_CAP_SPIRAM);
  if (!rx_buf) rx_buf = (char *)malloc(RX_CAP);
  NimBLEDevice::init("shelly-dash");
  /* bonding, no passkey, legacy pairing: what the Shelly accepted in the caravan firmware */
  NimBLEDevice::setSecurityAuth(true, false, false);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  NimBLEDevice::setMTU(247);
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scan_cb, true);
  scan->setActiveScan(true);  // names are in the scan response
  scan->setInterval(100);
  scan->setWindow(50);        // leave radio time for WiFi
  scan->setMaxResults(0);
  cl = NimBLEDevice::createClient();
  cl->setConnectTimeout(CONNECT_MS);
  started = true;
  xTaskCreatePinnedToCore(task_fn, "shelly-ble", 4096, NULL, 1, &task, 0);
  dev_register_worker(TR_BLE, task);
  logf("Bluetooth started; pairings stored %d of %d. Internal heap free %u",
       NimBLEDevice::getNumBonds(), BOND_SLOTS, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
