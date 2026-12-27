// esp32-S3-ws4-shelly-cp v0.3.0
/* Screenshot harness: the firmware's own UI code (ui.cpp, ui_settings.cpp, fonts)
   rendered by LVGL 8.4 on a PC, with example devices in place of real ones.
   Usage: shots <output folder>   (writes 480x480 RGB565 .raw files; topng.py makes PNGs) */
#include "app.h"

/* ---------------- platform stand-ins ---------------- */
static unsigned long ms = 600000;
unsigned long millis() { return ms; }
void delay(unsigned long d) { ms += d; }
size_t strlcpy(char *d, const char *s, size_t n) {
  size_t l = strlen(s);
  if (n) {
    size_t c = l < n - 1 ? l : n - 1;
    memcpy(d, s, c);
    d[c] = 0;
  }
  return l;
}
size_t strlcat(char *d, const char *s, size_t n) {
  size_t l = strlen(d);
  return l + strlcpy(d + l, s, n > l ? n - l : 0);
}
size_t heap_caps_get_free_size(uint32_t c) { return c == MALLOC_CAP_SPIRAM ? 7900000 : 98000; }
size_t heap_caps_get_largest_free_block(uint32_t) { return 61000; }

/* ---------------- firmware stand-ins, with example data ---------------- */
Settings settings;
DevCfg dev_cfg[MAX_DEV];
bool log_verbose = false;
volatile bool ui_awake = true;
static DevState st[MAX_DEV];

void logf(const char *, ...) {}
void log_fault(const char *, ...) {}
void cfg_lock() {}
void cfg_unlock() {}
void cfg_save_settings() {}
void cfg_save_devices() {}
void set_backlight(uint8_t) {}
void dev_get(int i, DevState *o) { *o = st[i]; }
void dev_set(int, bool) {}
void dev_toggle(int) {}
void dev_refresh(int) {}
void dev_all_off() {}
int dev_count() { int n = 0; for (auto &d : dev_cfg) n += d.used; return n; }
int dev_add(const DevCfg &) { return -1; }
void dev_remove(int) {}
void dev_move(int, int) {}
void dev_changed(int) {}
bool dev_has_ble() { for (auto &d : dev_cfg) if (d.used && d.transport == TR_BLE) return true; return false; }
bool net_connected() { return true; }
const char *net_status_text() { return "Connected (192.168.1.47)"; }
void net_reconnect() {}
int net_scan_networks(char[][33], int8_t *, int) { return 0; }
bool net_time_ok() { return true; }
void net_search_start() {}
bool net_search_running() { return false; }
int net_search_results(FoundWifi *out, int max) {
  FoundWifi f[] = {
    { "shellyplugsg3-8cbfea9e1d44", "192.168.1.61", "PlugSG3", 2, 1, 0, {}, false },
    { "shellypro4pm-ec62608a4c11", "192.168.1.64", "Pro4PM", 2, 4, 0, {}, false },
    { "shellyplus1pm-a8032ab91f20", "192.168.1.72", "Plus1PM", 2, 1, 2, { 100, 101 }, true },
    { "shelly1-98cdac2f1e3a", "192.168.1.70", "SHSW-1", 1, 1, 0, {}, false },
  };
  int n = 4 < max ? 4 : max;
  memcpy(out, f, n * sizeof(FoundWifi));
  return n;
}
void net_probe_start(const char *, const char *) {}
bool net_probe_running() { return false; }
bool net_probe_result(FoundWifi *) { return false; }
void ble_start() {}
void ble_search(bool) {}
int ble_search_results(FoundBle *out, int max) {
  FoundBle f[] = { { "ShellyPlugSG3-8CBFEA9E1D44", "8c:bf:ea:9e:1d:46", 0, -58, 1 },
                   { "ShellyPro1-30C6F7821A9C", "30:c6:f7:82:1a:9e", 0, -71, 1 } };
  int n = 2 < max ? 2 : max;
  memcpy(out, f, n * sizeof(FoundBle));
  return n;
}
int ble_bond_slots() { return 8; }
int ble_bonds_used() { return 2; }

static void add(const char *name, uint8_t icon, uint8_t tr, const char *addr, int on, float w) {
  for (int i = 0; i < MAX_DEV; i++) {
    if (dev_cfg[i].used) continue;
    DevCfg &c = dev_cfg[i];
    c.used = true;
    c.transport = tr;
    c.gen = 2;
    c.icon = icon;
    strlcpy(c.name, name, sizeof(c.name));
    if (tr == TR_BLE) strlcpy(c.mac, addr, sizeof(c.mac));
    else strlcpy(c.host, addr, sizeof(c.host));
    DevState &s = st[i];
    s.pending = -1;
    s.power = s.voltage = s.current = s.temp_c = s.energy_wh = NAN;
    if (on < 0) {  // not reachable
      s.fails = 3;
      strlcpy(s.status, "Not reachable", sizeof(s.status));
    } else {
      s.valid = true;
      s.on = on;
      s.has_power = !isnan(w);
      s.power = w;
      if (!isnan(w)) { s.voltage = 231; s.current = w / 231; s.energy_wh = 48210; s.temp_c = 41.5f; }
      s.updated = ms - 3000;
      strlcpy(s.status, "OK", sizeof(s.status));
    }
    return;
  }
}

static void example_data() {
  memset(dev_cfg, 0, sizeof(dev_cfg));
  settings.bright = 80;
  settings.dim_after_s = 120;
  settings.poll_wifi_s = 5;
  settings.poll_ble_s = 60;
  settings.confirm_off_all = true;
  strlcpy(settings.ssid, "Hemma", sizeof(settings.ssid));
  add("Kök", ICON_LIGHT, TR_WIFI, "192.168.1.61", 1, 42.5f);
  add("Vardagsrum", ICON_LIGHT, TR_WIFI, "192.168.1.64", 0, NAN);
  add("Kaffebryggare", ICON_COFFEE, TR_WIFI, "192.168.1.65", 1, 1180);
  add("Golvvärme bad", ICON_HEAT, TR_WIFI, "192.168.1.70", 0, 0);
  add("Pump", ICON_WATER, TR_BLE, "30:c6:f7:82:1a:9e", 0, NAN);
  add("Garage", ICON_PLUG, TR_WIFI, "192.168.1.72", -1, NAN);
  add("Ute", ICON_TEMP, TR_WIFI, "192.168.1.73", 0, NAN);
  dev_cfg[6].kind = KIND_TEMP;
  dev_cfg[6].channel = 100;
  st[6].temp_c = -3.5f;
  add("TV", ICON_TV, TR_BLE, "8c:bf:ea:9e:1d:46", 1, 64);
}

/* ---------------- rendering ---------------- */
static uint16_t fb[480 * 480];
static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *c) {
  for (int y = a->y1; y <= a->y2; y++)
    for (int x = a->x1; x <= a->x2; x++) fb[y * 480 + x] = (c++)->full;
  lv_disp_flush_ready(d);
}

static void shot(const char *dir, const char *name) {
  for (int k = 0; k < 40; k++) {  // let timers and animations settle
    lv_tick_inc(50);
    ms += 50;
    lv_timer_handler();
  }
  lv_obj_invalidate(lv_scr_act());
  lv_refr_now(NULL);
  char p[256];
  snprintf(p, sizeof(p), "%s/%s.raw", dir, name);
  FILE *f = fopen(p, "wb");
  fwrite(fb, 2, 480 * 480, f);
  fclose(f);
}

int main(int argc, char **argv) {
  const char *dir = argc > 1 ? argv[1] : ".";
  lv_init();
  static lv_disp_draw_buf_t db;
  static lv_color_t buf[480 * 480];
  lv_disp_draw_buf_init(&db, buf, NULL, 480 * 480);
  static lv_disp_drv_t dd;
  lv_disp_drv_init(&dd);
  dd.hor_res = 480;
  dd.ver_res = 480;
  dd.flush_cb = flush;
  dd.draw_buf = &db;
  dd.full_refresh = 1;
  lv_disp_drv_register(&dd);

  example_data();
  ui_build();
  shot(dir, "1_dashboard");
  lv_obj_t *tv = NULL;  // page 2: the tileview is the dashboard's last-but-one child
  for (uint32_t k = 0; k < lv_obj_get_child_cnt(scr_dash); k++)
    if (lv_obj_check_type(lv_obj_get_child(scr_dash, k), &lv_tileview_class)) tv = lv_obj_get_child(scr_dash, k);
  if (tv) {
    lv_obj_set_tile_id(tv, 1, 0, LV_ANIM_OFF);
    shot(dir, "2_dashboard_page2");
    lv_obj_set_tile_id(tv, 0, 0, LV_ANIM_OFF);
  }
  ui_open_details(2);
  shot(dir, "3_details");
  ui_show_settings();  // closes the details
  shot(dir, "4_settings_devices");
  settings_open_add(false);
  shot(dir, "5_add_wifi");
  settings_on_hide();
  lv_timer_handler();
  settings_open_add(true);
  shot(dir, "6_add_bluetooth");
  settings_on_hide();
  lv_timer_handler();
  settings_edit_device(0);
  shot(dir, "7_edit");
  settings_on_hide();
  lv_timer_handler();
  settings_show_tab(1);
  shot(dir, "8_settings_wifi");
  settings_show_tab(2);
  shot(dir, "9_settings_display");

  /* empty start */
  ui_show_dashboard();
  memset(dev_cfg, 0, sizeof(dev_cfg));
  dash_rebuild();
  shot(dir, "0_first_start");
  return 0;
}
