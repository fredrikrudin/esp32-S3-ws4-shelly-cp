// esp32-S3-ws4-shelly-cp v0.2.0
/* The dashboard's buttons: what each one is switched to, and the requests waiting
   for the two workers (WiFi in shelly_http.cpp, Bluetooth in shelly_ble.cpp).

   The UI only asks (dev_set, dev_refresh); a worker picks the request up with
   dev_take_request() and reports back with dev_note_*(). Nothing here blocks. */
#include "app.h"

static SemaphoreHandle_t st_mtx = NULL;
static DevState st[MAX_DEV];
static volatile int8_t want_set[MAX_DEV];  // -1 nothing, 0 off, 1 on
static volatile bool want_read[MAX_DEV];
static uint32_t next_poll[MAX_DEV];        // worker side
static uint32_t last_try[MAX_DEV];
static TaskHandle_t worker[2] = { NULL, NULL };

volatile bool ui_awake = true;  // set by ui.cpp: the screen is lit (polling is slower while dimmed)

#define LOCK_ST() xSemaphoreTake(st_mtx, portMAX_DELAY)
#define UNLOCK_ST() xSemaphoreGive(st_mtx)

void dev_begin() {
  st_mtx = xSemaphoreCreateMutex();
  for (int i = 0; i < MAX_DEV; i++) {
    memset(&st[i], 0, sizeof(st[i]));
    st[i].pending = -1;
    st[i].power = st[i].voltage = st[i].current = st[i].temp_c = st[i].energy_wh = NAN;
    strlcpy(st[i].status, TR("Not read yet"), sizeof(st[i].status));
    want_set[i] = -1;
    want_read[i] = false;
    next_poll[i] = 0;
  }
}

void dev_register_worker(uint8_t transport, TaskHandle_t t) {
  if (transport < 2) worker[transport] = t;
}

void dev_wake_worker(uint8_t transport) {
  if (transport < 2 && worker[transport]) xTaskNotifyGive(worker[transport]);
}

static uint8_t transport_of(int i) {
  cfg_lock();
  uint8_t t = dev_cfg[i].transport;
  cfg_unlock();
  return t;
}

void dev_get(int i, DevState *out) {
  if (i < 0 || i >= MAX_DEV || !st_mtx) {
    memset(out, 0, sizeof(*out));
    return;
  }
  LOCK_ST();
  *out = st[i];
  UNLOCK_ST();
}

void dev_set(int i, bool on) {
  if (i < 0 || i >= MAX_DEV || !dev_cfg[i].used || dev_cfg[i].kind != KIND_SWITCH) return;
  LOCK_ST();
  st[i].pending = on ? 1 : 0;  // the button shows the tap at once, confirmed when the device answers
  UNLOCK_ST();
  want_set[i] = on ? 1 : 0;
  dev_wake_worker(transport_of(i));
}

void dev_toggle(int i) {
  if (i >= 0 && i < MAX_DEV && dev_cfg[i].kind == KIND_TEMP) {  // a sensor: a tap reads it now
    dev_refresh(i);
    return;
  }
  DevState s;
  dev_get(i, &s);
  bool now = s.pending >= 0 ? s.pending : s.on;
  /* GUESS: an unknown state (never read, or not reachable) is treated as off,
     so the first tap switches on. */
  dev_set(i, !now);
}

void dev_refresh(int i) {
  bool w[2] = { false, false };
  for (int k = 0; k < MAX_DEV; k++) {
    if ((i < 0 || i == k) && dev_cfg[k].used) {
      want_read[k] = true;
      w[transport_of(k)] = true;
    }
  }
  if (w[0]) dev_wake_worker(TR_WIFI);
  if (w[1]) dev_wake_worker(TR_BLE);
}

void dev_all_off() {
  for (int i = 0; i < MAX_DEV; i++) {
    if (!dev_cfg[i].used || dev_cfg[i].kind != KIND_SWITCH) continue;
    DevState s;
    dev_get(i, &s);
    /* also the ones whose state isn't known: "all off" should mean all off */
    if (s.on || !s.valid || s.pending == 1) dev_set(i, false);
  }
}

int dev_count() {
  int n = 0;
  for (auto &d : dev_cfg) n += d.used;
  return n;
}

bool dev_has_ble() {
  for (auto &d : dev_cfg)
    if (d.used && d.transport == TR_BLE) return true;
  return false;
}

static void clear_state(int i) {
  LOCK_ST();
  memset(&st[i], 0, sizeof(st[i]));
  st[i].pending = -1;
  st[i].power = st[i].voltage = st[i].current = st[i].temp_c = st[i].energy_wh = NAN;
  strlcpy(st[i].status, TR("Not read yet"), sizeof(st[i].status));
  UNLOCK_ST();
  want_set[i] = -1;
  want_read[i] = false;
  next_poll[i] = 0;
}

int dev_add(const DevCfg &c) {
  int slot = -1;
  cfg_lock();
  for (int i = 0; i < MAX_DEV && slot < 0; i++)
    if (!dev_cfg[i].used) slot = i;
  if (slot >= 0) {
    dev_cfg[slot] = c;
    dev_cfg[slot].used = true;
  }
  cfg_unlock();
  if (slot < 0) return -1;
  clear_state(slot);
  cfg_save_devices();
  logf("Device %d added: %s (%s %s, output %u)", slot + 1, c.name, c.transport == TR_BLE ? "Bluetooth" : "WiFi",
       c.transport == TR_BLE ? c.mac : c.host, c.channel);
  dev_refresh(slot);  // Bluetooth: pairs now, while the Shelly is still in pairing mode
  return slot;
}

void dev_remove(int i) {
  if (i < 0 || i >= MAX_DEV || !dev_cfg[i].used) return;
  DevCfg old;
  cfg_lock();
  old = dev_cfg[i];
  memset(&dev_cfg[i], 0, sizeof(DevCfg));
  /* close the gap, so the dashboard keeps its order */
  for (int k = i; k < MAX_DEV - 1; k++) dev_cfg[k] = dev_cfg[k + 1];
  memset(&dev_cfg[MAX_DEV - 1], 0, sizeof(DevCfg));
  cfg_unlock();
  LOCK_ST();
  for (int k = i; k < MAX_DEV - 1; k++) st[k] = st[k + 1];
  UNLOCK_ST();
  for (int k = i; k < MAX_DEV - 1; k++) {
    want_set[k] = want_set[k + 1];
    want_read[k] = want_read[k + 1];
    next_poll[k] = next_poll[k + 1];
  }
  clear_state(MAX_DEV - 1);
  /* a Bluetooth pairing is given back once no other button uses that Shelly */
  if (old.transport == TR_BLE) {
    bool still = false;
    for (auto &d : dev_cfg)
      if (d.used && d.transport == TR_BLE && !strcasecmp(d.mac, old.mac)) still = true;
    if (!still) ble_forget(old.mac, old.addr_type);
  }
  cfg_save_devices();
  logf("Device removed: %s", old.name);
}

void dev_move(int i, int dir) {
  int j = i + dir;
  if (i < 0 || j < 0 || i >= MAX_DEV || j >= MAX_DEV || !dev_cfg[i].used || !dev_cfg[j].used) return;
  cfg_lock();
  DevCfg t = dev_cfg[i];
  dev_cfg[i] = dev_cfg[j];
  dev_cfg[j] = t;
  cfg_unlock();
  LOCK_ST();
  DevState s = st[i];
  st[i] = st[j];
  st[j] = s;
  UNLOCK_ST();
  int8_t ws = want_set[i];
  want_set[i] = want_set[j];
  want_set[j] = ws;
  bool wr = want_read[i];
  want_read[i] = want_read[j];
  want_read[j] = wr;
  uint32_t np = next_poll[i];
  next_poll[i] = next_poll[j];
  next_poll[j] = np;
  cfg_save_devices();
}

void dev_changed(int i) {
  cfg_save_devices();
  dev_refresh(i);  // the address or output may have changed
}

/* ---------- for the workers ---------- */
/* A switch first, then a read someone asked for, then a regular read that is due.
   While the screen is dimmed WiFi devices are read once a minute and Bluetooth
   devices not at all (each read is a connection). After failures the regular
   read waits longer: 2, 4, 8 times. */
bool dev_take_request(uint8_t transport, int *idx, int *set) {
  uint32_t now = millis();
  for (int i = 0; i < MAX_DEV; i++) {
    if (!dev_cfg[i].used || dev_cfg[i].transport != transport) continue;
    if (want_set[i] >= 0) {
      *idx = i;
      *set = want_set[i];
      want_set[i] = -1;
      want_read[i] = false;  // a switch reads the state back anyway
      return true;
    }
  }
  for (int i = 0; i < MAX_DEV; i++) {
    if (!dev_cfg[i].used || dev_cfg[i].transport != transport) continue;
    if (want_read[i]) {
      *idx = i;
      *set = -1;
      want_read[i] = false;
      return true;
    }
  }
  uint32_t every_s;
  if (transport == TR_WIFI) every_s = ui_awake ? settings.poll_wifi_s : 60;
  else every_s = ui_awake ? settings.poll_ble_s : 0;
  if (!every_s) return false;
  for (int i = 0; i < MAX_DEV; i++) {
    if (!dev_cfg[i].used || dev_cfg[i].transport != transport) continue;
    if (!next_poll[i]) next_poll[i] = now + 2000UL + i * 700UL;  // spread out after start
    if ((int32_t)(now - next_poll[i]) < 0) continue;
    uint8_t f;
    LOCK_ST();
    f = st[i].fails;
    UNLOCK_ST();
    next_poll[i] = now + (every_s * 1000UL << (f > 3 ? 3 : f));
    *idx = i;
    *set = -1;
    return true;
  }
  return false;
}

bool dev_take_sibling(int i, uint32_t done, int *j, int *set) {
  for (int k = 0; k < MAX_DEV; k++) {
    if (k == i || (done & (1UL << k)) || !dev_cfg[k].used || dev_cfg[k].transport != dev_cfg[i].transport) continue;
    if (strcasecmp(dev_cfg[k].mac, dev_cfg[i].mac)) continue;
    *j = k;
    *set = want_set[k];
    want_set[k] = -1;
    want_read[k] = false;
    uint32_t every_s = settings.poll_ble_s ? settings.poll_ble_s : 60;
    next_poll[k] = millis() + every_s * 1000UL;  // read now: its own turn comes a round later
    return true;
  }
  return false;
}

uint32_t dev_last_try(int i) {
  return (i >= 0 && i < MAX_DEV) ? last_try[i] : 0;
}

void dev_note_busy(int i, bool busy) {
  if (busy) last_try[i] = millis();
  LOCK_ST();
  st[i].busy = busy;
  UNLOCK_ST();
}

void dev_note_ok(int i, bool on, float power, float voltage, float current) {
  LOCK_ST();
  DevState &d = st[i];
  d.valid = true;
  d.on = on;
  d.pending = -1;
  d.has_power = !isnan(power);
  d.power = power;
  d.voltage = voltage;
  d.current = current;
  d.fails = 0;
  d.updated = millis();
  strlcpy(d.status, TR("OK"), sizeof(d.status));
  UNLOCK_ST();
}

void dev_note_extra(int i, float temp_c, float energy_wh) {
  LOCK_ST();
  st[i].temp_c = temp_c;
  st[i].energy_wh = energy_wh;
  UNLOCK_ST();
}

void dev_note_fail(int i, const char *why) {
  LOCK_ST();
  DevState &d = st[i];
  if (d.fails < 255) d.fails++;
  if (d.fails >= 2) d.valid = false;  // don't keep showing a state we can't confirm
  d.pending = -1;                      // the tap didn't happen: show the last known state
  strlcpy(d.status, why, sizeof(d.status));
  uint8_t n = d.fails;
  UNLOCK_ST();
  if (n <= 3 || n % 10 == 0) log_fault("Device %d (%s): %s (%u in a row)", i + 1, dev_cfg[i].name, why, n);
}

void dev_note_status(int i, const char *txt) {
  LOCK_ST();
  strlcpy(st[i].status, txt, sizeof(st[i].status));
  UNLOCK_ST();
}
