// esp32-S3-ws4-shelly-cp v0.2.0
/* The dashboard: a grid of big buttons, one per Shelly output, 6 to a page
   (swipe sideways for the next page). Tap switches; press and hold shows the
   details. The header has the clock, WiFi and Bluetooth state, All off and
   the way into Settings.

   Nothing here talks to a device: taps become requests (devices.cpp) and a
   timer draws what the workers have found out. */
#include "app.h"
#include <time.h>

lv_obj_t *scr_dash = NULL, *scr_settings = NULL;

static lv_obj_t *lbl_clock, *lbl_wifi, *lbl_bt, *btn_alloff, *tv, *lbl_empty, *btn_empty, *dots;
static int pages = 0;

struct Tile {
  lv_obj_t *box, *icon, *name, *value, *sub;
};
static Tile tiles[MAX_DEV];
static int8_t long_pressed = -1;  // a long press must not also toggle on release

/* ---------- helpers shared with ui_settings.cpp ---------- */
void set_label(lv_obj_t *l, const char *txt) {
  if (strcmp(lv_label_get_text(l), txt)) lv_label_set_text(l, txt);
}

lv_obj_t *make_btn(lv_obj_t *parent, const char *txt, lv_event_cb_t cb, void *user) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, FONT_UI, 0);
  lv_obj_center(l);
  lv_obj_set_style_pad_hor(b, 14, 0);
  lv_obj_set_style_pad_ver(b, 10, 0);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
  return b;
}

static const char *const ICONS[ICON_COUNT] = {
  "\xEF\x80\x91",  // power
  "\xEF\x83\xAB",  // lightbulb
  "\xEF\x87\xA6",  // plug
  "\xEF\x81\xAD",  // fire (heater)
  "\xEF\xA1\xA3",  // fan
  "\xEF\x81\x83",  // droplet (pump, water)
  "\xEF\x8B\x9C",  // snowflake (fridge, AC)
  "\xEF\x89\xAC",  // tv
  "\xEF\x9E\xB6",  // mug (kettle, coffee)
  "\xEF\x97\x9F",  // battery (charger)
  "\xEF\x8B\x89",  // thermometer
};
static const char *const ICON_NAMES[ICON_COUNT] = { "Power", "Light", "Plug", "Heater", "Fan", "Water", "Cooling", "TV", "Kettle", "Charger", "Temperature" };

const char *icon_symbol(uint8_t icon) {
  return ICONS[icon < ICON_COUNT ? icon : 0];
}
const char *icon_name(uint8_t icon) {
  return ICON_NAMES[icon < ICON_COUNT ? icon : 0];
}

void ui_ago(char *b, size_t n, uint32_t ms) {
  uint32_t s = ms / 1000;
  if (s < 60) snprintf(b, n, TR("%us ago"), (unsigned)s);
  else if (s < 3600) snprintf(b, n, TR("%u min ago"), (unsigned)(s / 60));
  else snprintf(b, n, TR("%u h ago"), (unsigned)(s / 3600));
}

static void style_screen(lv_obj_t *s) {
  lv_obj_set_style_bg_color(s, lv_color_hex(COL_BG), 0);
  lv_obj_set_style_text_color(s, lv_color_hex(COL_TEXT), 0);
  lv_obj_set_style_text_font(s, FONT_UI, 0);
  lv_obj_clear_flag(s, LV_OBJ_FLAG_SCROLLABLE);
}

/* ---------- details (press and hold) ---------- */
static lv_obj_t *det = NULL, *det_body = NULL;
static int det_idx = -1;

static void det_close() {
  if (det) lv_obj_del(det);
  det = NULL;
  det_idx = -1;
}

static void det_close_cb(lv_event_t *) {
  det_close();
}

static void det_refresh_cb(lv_event_t *) {
  if (det_idx >= 0) dev_refresh(det_idx);
}

static void det_edit_cb(lv_event_t *) {
  int i = det_idx;
  det_close();
  ui_show_settings();
  settings_edit_device(i);
}

static void det_update() {
  if (!det || det_idx < 0) return;
  DevCfg c;
  cfg_lock();
  c = dev_cfg[det_idx];
  cfg_unlock();
  DevState s;
  dev_get(det_idx, &s);
  char b[440], a[24], pw[160] = "";
  int k = 0;
  if (s.valid && !isnan(s.power)) {
    k += snprintf(pw + k, sizeof(pw) - k, "\nPower: %.1f W", s.power);
    if (!isnan(s.voltage)) k += snprintf(pw + k, sizeof(pw) - k, "   %.0f V", s.voltage);
    if (!isnan(s.current)) k += snprintf(pw + k, sizeof(pw) - k, "   %.2f A", s.current);
  }
  if (s.valid && !isnan(s.energy_wh))
    k += snprintf(pw + k, sizeof(pw) - k, s.energy_wh < 10000 ? "\nEnergy: %.0f Wh" : "\nEnergy: %.1f kWh",
                  s.energy_wh < 10000 ? s.energy_wh : s.energy_wh / 1000);
  if (s.valid && !isnan(s.temp_c) && c.kind == KIND_SWITCH)
    k += snprintf(pw + k, sizeof(pw) - k, "\nDevice temperature: %.1f \xC2\xB0" "C", s.temp_c);
  if (s.updated) ui_ago(a, sizeof(a), millis() - s.updated);
  else strcpy(a, TR("never"));
  char state[24];
  if (s.busy) strcpy(state, TR("asking..."));
  else if (!s.valid) strcpy(state, TR("unknown"));
  else if (c.kind == KIND_TEMP) snprintf(state, sizeof(state), "%.1f \xC2\xB0" "C", s.temp_c);
  else strcpy(state, s.on ? TR("ON") : TR("OFF"));
  snprintf(b, sizeof(b), "%s\n%s: %s%s\nRead: %s\nLast result: %s\n\n%s %s, %s %u%s",
           c.name, c.kind == KIND_TEMP ? TR("Temperature") : TR("State"), state, pw, a, s.status,
           c.transport == TR_BLE ? TR("Bluetooth") : TR("WiFi"), c.transport == TR_BLE ? c.mac : c.host, c.kind == KIND_TEMP ? TR("sensor") : TR("output"), c.channel,
           c.transport == TR_WIFI ? (c.gen >= 2 ? " (Gen2+)" : " (Gen1)") : "");
  set_label(det_body, b);
}

static void det_open(int i) {
  det_close();
  det_idx = i;
  det = lv_obj_create(lv_layer_top());
  lv_obj_set_size(det, 480, 480);
  lv_obj_set_style_bg_color(det, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(det, LV_OPA_70, 0);
  lv_obj_set_style_border_width(det, 0, 0);
  lv_obj_set_style_radius(det, 0, 0);
  lv_obj_clear_flag(det, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(det, det_close_cb, LV_EVENT_CLICKED, NULL);  // a tap outside closes it

  lv_obj_t *p = lv_obj_create(det);
  lv_obj_set_size(p, 420, 330);
  lv_obj_center(p);
  lv_obj_set_style_bg_color(p, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_style_border_width(p, 0, 0);
  lv_obj_set_style_text_color(p, lv_color_hex(COL_TEXT), 0);
  lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);  // taps on the panel itself don't close

  det_body = lv_label_create(p);
  lv_obj_set_width(det_body, 390);
  lv_obj_set_style_text_font(det_body, FONT_UI, 0);
  lv_label_set_long_mode(det_body, LV_LABEL_LONG_WRAP);
  lv_label_set_text(det_body, "");
  lv_obj_align(det_body, LV_ALIGN_TOP_LEFT, 0, 0);

  lv_obj_t *b = make_btn(p, LV_SYMBOL_REFRESH " Read", det_refresh_cb, NULL);
  lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  b = make_btn(p, LV_SYMBOL_EDIT " Edit", det_edit_cb, NULL);
  lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, 0);
  b = make_btn(p, TR("Close"), det_close_cb, NULL);
  lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  det_update();
}

void ui_open_details(int i) {  // also used by the screenshot tool
  det_open(i);
}

/* ---------- tiles ---------- */
static void tile_cb(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) long_pressed = -1;
  else if (code == LV_EVENT_LONG_PRESSED) {
    long_pressed = i;
    det_open(i);
  } else if (code == LV_EVENT_SHORT_CLICKED && long_pressed != i) {
    dev_toggle(i);
  }
}

static void dash_draw();

static void make_tile(lv_obj_t *page, int i, int slot) {
  Tile &t = tiles[i];
  const int W = 222, H = 116, GAP = 12;
  t.box = lv_obj_create(page);
  lv_obj_set_size(t.box, W, H);
  lv_obj_set_pos(t.box, GAP + (slot % 2) * (W + GAP), 6 + (slot / 2) * (H + 10));
  lv_obj_set_style_radius(t.box, 16, 0);
  lv_obj_set_style_border_width(t.box, 0, 0);
  lv_obj_set_style_pad_all(t.box, 12, 0);
  lv_obj_set_style_bg_color(t.box, lv_color_hex(COL_TILE_OFF), 0);
  lv_obj_clear_flag(t.box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(t.box, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);  // swipes still go to the pages
  lv_obj_add_flag(t.box, LV_OBJ_FLAG_EVENT_BUBBLE);
  /* pressed: a little darker, so the tap is felt */
  lv_obj_set_style_bg_opa(t.box, LV_OPA_80, LV_STATE_PRESSED);
  lv_obj_set_style_transform_width(t.box, -3, LV_STATE_PRESSED);
  lv_obj_set_style_transform_height(t.box, -3, LV_STATE_PRESSED);
  lv_obj_add_event_cb(t.box, tile_cb, LV_EVENT_PRESSED, (void *)(intptr_t)i);
  lv_obj_add_event_cb(t.box, tile_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
  lv_obj_add_event_cb(t.box, tile_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);

  t.icon = lv_label_create(t.box);
  lv_obj_set_style_text_font(t.icon, &font_icons_36, 0);
  lv_obj_align(t.icon, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_label_set_text(t.icon, "");

  t.value = lv_label_create(t.box);
  lv_obj_set_style_text_font(t.value, FONT_MID, 0);
  lv_obj_align(t.value, LV_ALIGN_TOP_RIGHT, 0, 0);
  lv_label_set_text(t.value, "");

  t.name = lv_label_create(t.box);
  lv_obj_set_style_text_font(t.name, FONT_MID, 0);
  lv_obj_set_width(t.name, W - 24);
  lv_label_set_long_mode(t.name, LV_LABEL_LONG_DOT);
  lv_obj_align(t.name, LV_ALIGN_BOTTOM_LEFT, 0, -18);
  lv_label_set_text(t.name, "");

  t.sub = lv_label_create(t.box);
  lv_obj_set_style_text_font(t.sub, FONT_SMALL, 0);
  lv_obj_set_width(t.sub, W - 24);
  lv_label_set_long_mode(t.sub, LV_LABEL_LONG_DOT);
  lv_obj_align(t.sub, LV_ALIGN_BOTTOM_LEFT, 0, 2);
  lv_label_set_text(t.sub, "");
}

static void page_changed_cb(lv_event_t *) {
  dash_draw();
}

/* Built again whenever the device list changes (back from Settings) */
void dash_rebuild() {
  det_close();
  int n = dev_count();
  int want = n ? (n + TILES_PER_PAGE - 1) / TILES_PER_PAGE : 0;
  if (tv) lv_obj_del(tv);
  memset(tiles, 0, sizeof(tiles));
  tv = lv_tileview_create(scr_dash);
  lv_obj_set_size(tv, 480, 392);
  lv_obj_set_pos(tv, 0, 60);
  lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, 0);
  lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_event_cb(tv, page_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
  pages = want;
  int k = 0;
  for (int p = 0; p < want; p++) {
    lv_dir_t dir = (lv_dir_t)((p > 0 ? LV_DIR_LEFT : 0) | (p < want - 1 ? LV_DIR_RIGHT : 0));
    lv_obj_t *page = lv_tileview_add_tile(tv, p, 0, dir);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    for (int s = 0; s < TILES_PER_PAGE && k < MAX_DEV; k++) {
      if (!dev_cfg[k].used) continue;
      make_tile(page, k, s++);
    }
  }
  if (n) lv_obj_add_flag(lbl_empty, LV_OBJ_FLAG_HIDDEN), lv_obj_add_flag(btn_empty, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_clear_flag(lbl_empty, LV_OBJ_FLAG_HIDDEN), lv_obj_clear_flag(btn_empty, LV_OBJ_FLAG_HIDDEN);
  if (n) lv_obj_clear_flag(btn_alloff, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(btn_alloff, LV_OBJ_FLAG_HIDDEN);
  dash_draw();
}

static int current_page() {
  if (!tv || !pages) return 0;
  lv_obj_t *act = lv_tileview_get_tile_act(tv);
  return act ? lv_obj_get_x(act) / 480 : 0;
}

static void draw_tile(int i, uint32_t now) {
  Tile &t = tiles[i];
  if (!t.box) return;
  DevCfg c;
  cfg_lock();
  c = dev_cfg[i];
  cfg_unlock();
  DevState s;
  dev_get(i, &s);

  bool sensor = c.kind == KIND_TEMP;
  bool on = !sensor && (s.pending >= 0 ? s.pending : (s.valid && s.on));
  bool offline = !s.valid && s.fails > 0 && s.pending < 0;
  lv_color_t bg = lv_color_hex(on ? COL_TILE_ON : COL_TILE_OFF);
  lv_color_t fg = lv_color_hex(on ? COL_DARK_TEXT : COL_TEXT);
  lv_obj_set_style_bg_color(t.box, bg, 0);
  lv_obj_set_style_text_color(t.box, fg, 0);
  /* not confirmed yet (just tapped): a thin outline until the device answers */
  lv_obj_set_style_border_width(t.box, s.pending >= 0 ? 3 : (offline ? 2 : 0), 0);
  lv_obj_set_style_border_color(t.box, lv_color_hex(offline ? COL_ERR : COL_TEXT), 0);
  lv_obj_set_style_text_color(t.icon, on ? fg : lv_color_hex(offline ? COL_GREY : (sensor ? COL_ACCENT : COL_TEXT)), 0);
  lv_obj_set_style_text_font(t.value, sensor ? FONT_BIG : FONT_MID, 0);

  set_label(t.icon, icon_symbol(c.icon));
  set_label(t.name, c.name);

  char b[48];
  if (s.pending >= 0 || s.busy) strcpy(b, LV_SYMBOL_REFRESH);
  else if (!s.valid) strcpy(b, offline ? LV_SYMBOL_WARNING : "--");
  else if (sensor) snprintf(b, sizeof(b), "%.1f \xC2\xB0" "C", s.temp_c);
  else if (s.has_power && (s.on || s.power > 0.5f)) snprintf(b, sizeof(b), s.power < 100 ? "%.1f W" : "%.0f W", s.power);
  else strlcpy(b, s.on ? TR("ON") : TR("OFF"), sizeof(b));
  set_label(t.value, b);
  lv_obj_set_style_text_color(t.value, offline ? lv_color_hex(COL_ERR) : fg, 0);

  /* the small line: where it is reached, or what went wrong */
  if (offline) strlcpy(b, s.status, sizeof(b));
  else if (!s.valid) strlcpy(b, s.busy ? TR("Asking...") : s.status, sizeof(b));
  else if (sensor) {
    char a[24];
    ui_ago(a, sizeof(a), now - s.updated);
    snprintf(b, sizeof(b), "%s%s", c.transport == TR_BLE ? LV_SYMBOL_BLUETOOTH " " : "", a);
  } else if (!isnan(s.temp_c))  // the device's own temperature
    snprintf(b, sizeof(b), "%s%s  \xC2\xB7  %.0f \xC2\xB0" "C", c.transport == TR_BLE ? LV_SYMBOL_BLUETOOTH " " : "",
             s.on ? TR("On") : TR("Off"), s.temp_c);
  else snprintf(b, sizeof(b), "%s%s", c.transport == TR_BLE ? LV_SYMBOL_BLUETOOTH " " : "", s.on ? TR("On") : TR("Off"));
  set_label(t.sub, b);
  lv_obj_set_style_text_color(t.sub, on ? lv_color_hex(0x4A3A10) : lv_color_hex(offline ? COL_ERR : COL_GREY), 0);
}

static void dash_draw() {
  if (!scr_dash) return;
  uint32_t now = millis();
  for (int i = 0; i < MAX_DEV; i++) draw_tile(i, now);
  /* page dots */
  char b[64] = "";
  if (pages > 1) {
    int cur = current_page(), k = 0;
    for (int p = 0; p < pages && k < 30; p++) k += snprintf(b + k, sizeof(b) - k, "%s", p == cur ? "#ECEFF1 " LV_SYMBOL_BULLET "# " : "#5A626C " LV_SYMBOL_BULLET "# ");
  }
  set_label(dots, b);
}

/* ---------- header ---------- */
static void alloff_do_cb(lv_event_t *e) {
  lv_obj_t *mb = lv_event_get_current_target(e);
  const char *t = lv_msgbox_get_active_btn_text(mb);
  if (t && !strcmp(t, TR("All off"))) dev_all_off();
  lv_msgbox_close(mb);
}

static void alloff_cb(lv_event_t *) {
  if (!settings.confirm_off_all) {
    dev_all_off();
    return;
  }
  static const char *btns[] = { TR("All off"), TR("Cancel"), "" };
  lv_obj_t *mb = lv_msgbox_create(NULL, TR("Switch everything off?"), TR("Every button on the dashboard is switched off."), btns, false);
  lv_obj_set_width(mb, 360);
  lv_obj_center(mb);
  lv_obj_add_event_cb(mb, alloff_do_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

static void gear_cb(lv_event_t *) {
  ui_show_settings();
}

static void header_draw() {
  char b[16] = "";
  if (net_time_ok()) {
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(b, sizeof(b), "%H:%M", &tm);
  } else strcpy(b, "Shelly");
  set_label(lbl_clock, b);
  lv_obj_set_style_text_color(lbl_wifi, lv_color_hex(net_connected() ? COL_OK : COL_ERR), 0);
  if (dev_has_ble()) lv_obj_clear_flag(lbl_bt, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(lbl_bt, LV_OBJ_FLAG_HIDDEN);
}

static void dash_timer(lv_timer_t *) {
  if (lv_scr_act() == scr_dash) {
    header_draw();
    dash_draw();
    det_update();
  } else if (lv_scr_act() == scr_settings) settings_timer();
}

/* ---------- screen dimming ----------
   After settings.dim_after_s without a touch the backlight goes down. The tap
   that wakes it is caught by a see-through layer on top, so it doesn't also
   switch whatever was under the finger. */
static lv_obj_t *wake_layer = NULL;
static bool dimmed = false;

static void wake_cb(lv_event_t *) {
  if (!dimmed) return;
  dimmed = false;
  ui_awake = true;
  set_backlight(settings.bright);
  lv_obj_del_async(wake_layer);
  wake_layer = NULL;
  dev_refresh(-1);  // show fresh states at once
}

void ui_service() {
  if (dimmed || !settings.dim_after_s) return;
  if (lv_disp_get_inactive_time(NULL) < (uint32_t)settings.dim_after_s * 1000UL) return;
  dimmed = true;
  ui_awake = false;
  det_close();
  if (lv_scr_act() != scr_dash) ui_show_dashboard();  // GUESS: always wake up on the dashboard
  set_backlight(settings.dim_bright);
  wake_layer = lv_obj_create(lv_layer_top());
  lv_obj_set_size(wake_layer, 480, 480);
  lv_obj_set_style_bg_opa(wake_layer, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(wake_layer, 0, 0);
  lv_obj_add_flag(wake_layer, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(wake_layer, wake_cb, LV_EVENT_PRESSED, NULL);
}

/* ---------- screens ---------- */
void ui_show_dashboard() {
  if (lv_scr_act() == scr_settings) settings_on_hide();
  dash_rebuild();
  lv_scr_load(scr_dash);
}

void ui_show_settings() {
  det_close();
  settings_on_show();
  lv_scr_load(scr_settings);
}

void ui_build() {
  /* LVGL's default theme in dark mode: lists, text fields and dropdowns match the screens */
  lv_disp_t *disp = lv_disp_get_default();
  lv_theme_t *th = lv_theme_default_init(disp, lv_color_hex(COL_ACCENT), lv_color_hex(COL_TILE_ON), true, FONT_UI);
  lv_disp_set_theme(disp, th);

  scr_dash = lv_obj_create(NULL);
  style_screen(scr_dash);

  /* header */
  lbl_clock = lv_label_create(scr_dash);
  lv_obj_set_style_text_font(lbl_clock, FONT_BIG, 0);
  lv_obj_set_pos(lbl_clock, 16, 12);
  lv_label_set_text(lbl_clock, "");

  lbl_wifi = lv_label_create(scr_dash);
  lv_label_set_text(lbl_wifi, LV_SYMBOL_WIFI);
  lv_obj_set_style_text_font(lbl_wifi, &lv_font_montserrat_20, 0);
  lv_obj_set_pos(lbl_wifi, 130, 18);

  lbl_bt = lv_label_create(scr_dash);
  lv_label_set_text(lbl_bt, LV_SYMBOL_BLUETOOTH);
  lv_obj_set_style_text_font(lbl_bt, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(lbl_bt, lv_color_hex(COL_ACCENT), 0);
  lv_obj_set_pos(lbl_bt, 162, 18);

  btn_alloff = make_btn(scr_dash, LV_SYMBOL_POWER " All off", alloff_cb, NULL);
  lv_obj_set_style_bg_color(btn_alloff, lv_color_hex(COL_PANEL), 0);
  lv_obj_align(btn_alloff, LV_ALIGN_TOP_RIGHT, -76, 8);

  lv_obj_t *gear = make_btn(scr_dash, LV_SYMBOL_SETTINGS, gear_cb, NULL);
  lv_obj_set_style_bg_color(gear, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_size(gear, 56, 44);
  lv_obj_align(gear, LV_ALIGN_TOP_RIGHT, -12, 8);

  lbl_empty = lv_label_create(scr_dash);
  lv_obj_set_width(lbl_empty, 400);
  lv_obj_set_style_text_align(lbl_empty, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(lbl_empty, lv_color_hex(COL_GREY), 0);
  lv_label_set_text(lbl_empty, TR("No buttons yet.\n\nAdd your Shelly devices in Settings: they are found on your WiFi network or over Bluetooth."));
  lv_obj_align(lbl_empty, LV_ALIGN_CENTER, 0, -30);
  btn_empty = make_btn(scr_dash, LV_SYMBOL_PLUS " Add devices", gear_cb, NULL);
  lv_obj_align(btn_empty, LV_ALIGN_CENTER, 0, 70);

  dots = lv_label_create(scr_dash);
  lv_obj_set_style_text_color(dots, lv_color_hex(COL_GREY), 0);
  lv_obj_set_style_text_font(dots, &lv_font_montserrat_28, 0);
  lv_label_set_recolor(dots, true);
  lv_obj_align(dots, LV_ALIGN_BOTTOM_MID, 0, -8);
  lv_label_set_text(dots, "");

  scr_settings = lv_obj_create(NULL);
  style_screen(scr_settings);
  settings_build(scr_settings);

  dash_rebuild();
  header_draw();
  lv_scr_load(scr_dash);
  lv_timer_create(dash_timer, 250, NULL);  // 4 times a second: a tap's answer shows quickly
}
