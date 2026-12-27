// esp32-S3-ws4-shelly-cp v0.3.0
/* Settings: Devices (add, edit, order, remove), WiFi, Display.

   Adding a device:
   - WiFi: the network is searched (mDNS) and every Shelly found is listed with
     its switch outputs; tap one to add a button per output. An address can also
     be typed in (useful when mDNS doesn't get through, as on some mesh routers).
   - Bluetooth: Shelly devices in range are listed (active scan in short bursts
     while the panel is open); tap one to add it. The Shelly must be in pairing
     mode, since it is paired at once.

   Panels (add, edit) are full-screen objects on this screen, so the keyboard and
   the back button work the same everywhere. */
#include "app.h"

static lv_obj_t *scr, *tabs, *kb;
static lv_obj_t *t_dev, *t_wifi, *t_disp;
static lv_obj_t *dev_list;
static bool list_dirty = true;

/* ---------- keyboard ---------- */
static void kb_cb(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *ta = lv_keyboard_get_textarea(kb);
    if (ta) lv_obj_clear_state(ta, LV_STATE_FOCUSED);
  }
}

static void ta_cb(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  lv_obj_t *ta = lv_event_get_target(e);
  if (code == LV_EVENT_FOCUSED || code == LV_EVENT_CLICKED) {  // a re-click doesn't re-send FOCUSED
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_move_foreground(kb);
    lv_obj_clear_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_ON);
  } else if (code == LV_EVENT_DEFOCUSED) {
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  }
}

static lv_obj_t *make_ta(lv_obj_t *parent, const char *placeholder, int w) {
  lv_obj_t *ta = lv_textarea_create(parent);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_placeholder_text(ta, placeholder);
  lv_obj_set_width(ta, w);
  lv_obj_set_style_text_font(ta, FONT_UI, 0);
  lv_obj_add_event_cb(ta, ta_cb, LV_EVENT_ALL, NULL);
  return ta;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *txt, bool grey = false) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, txt);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, LV_PCT(100));
  if (grey) lv_obj_set_style_text_color(l, lv_color_hex(COL_GREY), 0);
  return l;
}

static lv_obj_t *make_row(lv_obj_t *parent) {
  lv_obj_t *r = lv_obj_create(parent);
  lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(r, 0, 0);
  lv_obj_set_style_pad_all(r, 0, 0);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(r, 10, 0);
  lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  return r;
}

static void column(lv_obj_t *o) {
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(o, 12, 0);
}

/* A full-screen panel with a title and a back arrow */
static lv_obj_t *panel_open(const char *title, lv_obj_t **body, lv_event_cb_t on_back) {
  lv_obj_t *p = lv_obj_create(scr);
  lv_obj_set_size(p, 480, 480);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_set_style_radius(p, 0, 0);
  lv_obj_set_style_border_width(p, 0, 0);
  lv_obj_set_style_bg_color(p, lv_color_hex(COL_BG), 0);
  lv_obj_set_style_pad_all(p, 0, 0);
  lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *back = make_btn(p, LV_SYMBOL_LEFT, on_back, p);
  lv_obj_set_style_bg_color(back, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_pos(back, 8, 8);
  lv_obj_t *t = lv_label_create(p);
  lv_obj_set_style_text_font(t, FONT_MID, 0);
  lv_label_set_text(t, title);
  lv_obj_set_pos(t, 76, 18);

  *body = lv_obj_create(p);
  lv_obj_set_size(*body, 480, 420);
  lv_obj_set_pos(*body, 0, 60);
  lv_obj_set_style_bg_opa(*body, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(*body, 0, 0);
  lv_obj_set_style_pad_hor(*body, 16, 0);
  column(*body);
  lv_obj_move_foreground(kb);
  return p;
}

static void panel_close(lv_obj_t *p) {
  lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  lv_keyboard_set_textarea(kb, NULL);
  lv_obj_del_async(p);
}

/* =====================================================================
   Edit one device
   ===================================================================== */
static lv_obj_t *ed = NULL, *ed_name, *ed_host, *ed_chan, *ed_icons, *ed_pass;
static int ed_idx = -1;

static void ed_back_cb(lv_event_t *) {
  panel_close(ed);
  ed = NULL;
  ed_idx = -1;
}

static void ed_save_cb(lv_event_t *) {
  if (ed_idx < 0) return;
  cfg_lock();
  DevCfg &c = dev_cfg[ed_idx];
  const char *n = lv_textarea_get_text(ed_name);
  if (n[0]) strlcpy(c.name, n, sizeof(c.name));
  strlcpy(c.pass, lv_textarea_get_text(ed_pass), sizeof(c.pass));  // empty: no password
  if (ed_host) {
    const char *h = lv_textarea_get_text(ed_host);
    if (h[0]) strlcpy(c.host, h, sizeof(c.host));
  }
  c.channel = lv_dropdown_get_selected(ed_chan) + (c.kind == KIND_TEMP ? 100 : 0);
  uint16_t ic = lv_btnmatrix_get_selected_btn(ed_icons);
  if (ic < ICON_COUNT) c.icon = ic;
  cfg_unlock();
  dev_changed(ed_idx);
  list_dirty = true;
  ed_back_cb(NULL);
}

static void ed_del_do_cb(lv_event_t *e) {
  lv_obj_t *mb = lv_event_get_current_target(e);
  const char *t = lv_msgbox_get_active_btn_text(mb);
  bool yes = t && !strcmp(t, TR("Remove"));
  lv_msgbox_close(mb);
  if (!yes || ed_idx < 0) return;
  dev_remove(ed_idx);
  list_dirty = true;
  ed_back_cb(NULL);
}

static void ed_del_cb(lv_event_t *) {
  static const char *btns[] = { TR("Remove"), TR("Cancel"), "" };
  lv_obj_t *mb = lv_msgbox_create(NULL, TR("Remove this button?"), TR("The Shelly itself is not changed."), btns, false);
  lv_obj_set_width(mb, 360);
  lv_obj_center(mb);
  lv_obj_add_event_cb(mb, ed_del_do_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

static void ed_move_cb(lv_event_t *e) {
  int dir = (int)(intptr_t)lv_event_get_user_data(e);
  int j = ed_idx + dir;
  if (j < 0 || j >= MAX_DEV || !dev_cfg[j].used) return;
  dev_move(ed_idx, dir);
  ed_idx = j;  // the panel follows the device
  list_dirty = true;
}

static const char *icon_map[ICON_COUNT + 2];

void settings_edit_device(int i) {
  if (i < 0 || i >= MAX_DEV || !dev_cfg[i].used) return;
  if (ed) lv_obj_del(ed);
  ed_idx = i;
  DevCfg c;
  cfg_lock();
  c = dev_cfg[i];
  cfg_unlock();
  lv_obj_t *body;
  ed = panel_open(TR("Edit button"), &body, ed_back_cb);

  make_label(body, TR("Name"), true);
  ed_name = make_ta(body, TR("Name on the button"), 440);
  lv_textarea_set_max_length(ed_name, sizeof(c.name) - 1);
  lv_textarea_set_text(ed_name, c.name);

  make_label(body, TR("Icon"), true);
  /* two rows of five icons */
  for (int k = 0, m = 0; k < ICON_COUNT; k++) {
    if (k == 5) icon_map[m++] = "\n";
    icon_map[m++] = icon_symbol(k);
    icon_map[m] = "";
  }
  ed_icons = lv_btnmatrix_create(body);
  lv_btnmatrix_set_map(ed_icons, icon_map);
  lv_btnmatrix_set_btn_ctrl_all(ed_icons, LV_BTNMATRIX_CTRL_CHECKABLE);
  lv_btnmatrix_set_one_checked(ed_icons, true);
  lv_btnmatrix_set_btn_ctrl(ed_icons, c.icon, LV_BTNMATRIX_CTRL_CHECKED);
  lv_btnmatrix_set_selected_btn(ed_icons, c.icon);
  lv_obj_set_style_text_font(ed_icons, &font_icons_20, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(ed_icons, lv_color_hex(COL_TILE_ON), (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_size(ed_icons, 440, 110);

  lv_obj_t *r = make_row(body);
  make_label(r, TR("Output"), true);
  lv_obj_set_width(lv_obj_get_child(r, 0), LV_SIZE_CONTENT);
  ed_chan = lv_dropdown_create(r);
  if (c.kind == KIND_TEMP) {  // the Add-on's sensors are numbered 100-104
    lv_label_set_text(lv_obj_get_child(r, 0), TR("Sensor"));
    lv_dropdown_set_options(ed_chan, "100\n101\n102\n103\n104");
    lv_dropdown_set_selected(ed_chan, c.channel >= 100 && c.channel <= 104 ? c.channel - 100 : 0);
  } else {
    lv_dropdown_set_options(ed_chan, "0 (first)\n1\n2\n3");
    lv_dropdown_set_selected(ed_chan, c.channel < 4 ? c.channel : 0);
  }
  lv_obj_set_width(ed_chan, 150);

  make_label(body, TR("Password (only if the Shelly has one; user admin)"), true);
  ed_pass = make_ta(body, TR("No password"), 440);
  lv_textarea_set_password_mode(ed_pass, true);
  lv_textarea_set_max_length(ed_pass, sizeof(c.pass) - 1);
  lv_textarea_set_text(ed_pass, c.pass);

  ed_host = NULL;
  if (c.transport == TR_WIFI) {
    make_label(body, TR("Address (IP or name)"), true);
    ed_host = make_ta(body, "192.168.1.50", 440);
    lv_textarea_set_max_length(ed_host, sizeof(c.host) - 1);
    lv_textarea_set_text(ed_host, c.host);
    char b[64];
    snprintf(b, sizeof(b), TR("WiFi, %s"), c.gen >= 2 ? "Gen2 or later" : "Gen1");
    make_label(body, b, true);
  } else {
    char b[64];
    snprintf(b, sizeof(b), TR("Bluetooth, %s"), c.mac);
    make_label(body, b, true);
  }

  r = make_row(body);
  make_btn(r, LV_SYMBOL_LEFT " Earlier", ed_move_cb, (void *)(intptr_t)-1);
  make_btn(r, "Later " LV_SYMBOL_RIGHT, ed_move_cb, (void *)(intptr_t)1);
  lv_obj_t *del = make_btn(r, LV_SYMBOL_TRASH, ed_del_cb, NULL);
  lv_obj_set_style_bg_color(del, lv_color_hex(COL_ERR), 0);

  lv_obj_t *save = make_btn(body, LV_SYMBOL_OK " Save", ed_save_cb, NULL);
  lv_obj_set_width(save, 440);
  lv_obj_set_style_bg_color(save, lv_color_hex(COL_OK), 0);
  lv_obj_set_style_text_color(save, lv_color_hex(COL_DARK_TEXT), 0);
}

/* =====================================================================
   Add over WiFi
   ===================================================================== */
static lv_obj_t *aw = NULL, *aw_list, *aw_status, *aw_ip, *aw_check, *aw_pass;
static FoundWifi aw_found[MAX_FOUND];
static int aw_n = -1;
static bool aw_probing = false;

static void add_wifi_device(const FoundWifi &f) {
  const char *pass = lv_textarea_get_text(aw_pass);
  if (f.auth && !pass[0]) {
    set_label(aw_status, TR("This Shelly has a password: type it in the Password field, then tap the device again."));
    return;
  }
  if (f.pass_wrong) {
    set_label(aw_status, TR("Wrong password for this Shelly (the user is always admin)."));
    return;
  }
  int outs = f.outputs ? f.outputs : 1;  // GUESS: unknown means one
  int added = 0;
  for (int k = 0; k < outs; k++) {
    DevCfg c;
    memset(&c, 0, sizeof(c));
    c.transport = TR_WIFI;
    c.gen = f.gen ? f.gen : 2;
    c.channel = k;
    c.icon = strcasestr(f.model, "plug") || strcasestr(f.name, "plug") ? ICON_PLUG : ICON_POWER;  // Plug S Gen3: "PlugSG3"
    strlcpy(c.host, f.host, sizeof(c.host));
    if (f.auth) strlcpy(c.pass, pass, sizeof(c.pass));
    if (outs > 1) snprintf(c.name, sizeof(c.name), "%.18s %d", f.name, k + 1);
    else strlcpy(c.name, f.name, sizeof(c.name));
    if (dev_add(c) >= 0) added++;
  }
  /* temperature sensors on an Add-on: a button each (a tap reads it) */
  for (int k = 0; k < f.temps; k++) {
    DevCfg c;
    memset(&c, 0, sizeof(c));
    c.transport = TR_WIFI;
    c.gen = f.gen ? f.gen : 2;
    c.kind = KIND_TEMP;
    c.channel = f.temp_ids[k];
    c.icon = ICON_TEMP;
    strlcpy(c.host, f.host, sizeof(c.host));
    if (f.auth) strlcpy(c.pass, pass, sizeof(c.pass));
    snprintf(c.name, sizeof(c.name), TR("Temperature %d"), k + 1);
    if (dev_add(c) >= 0) added++;
  }
  char b[96];
  if (added) snprintf(b, sizeof(b), TR("Added %d button(s) for %s. Rename them under Devices."), added, f.name);
  else snprintf(b, sizeof(b), TR("No room: the dashboard has %d buttons at most."), MAX_DEV);
  set_label(aw_status, b);
  list_dirty = true;
}

static void aw_pick_cb(lv_event_t *e) {
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (k < 0 || k >= aw_n) return;
  const FoundWifi &f = aw_found[k];
  /* with a password, ask the device again: its outputs and sensors can only
     be listed once it accepts the password */
  if (f.auth && lv_textarea_get_text(aw_pass)[0] && !aw_probing) {
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    net_probe_start(f.host, lv_textarea_get_text(aw_pass));
    aw_probing = true;
    set_label(aw_status, TR("Checking the password..."));
    return;
  }
  add_wifi_device(f);
}

static void aw_search_cb(lv_event_t *) {
  if (!net_connected()) {
    set_label(aw_status, TR("Connect to WiFi first (WiFi tab)."));
    return;
  }
  net_search_start();
  aw_n = -1;
  lv_obj_clean(aw_list);
  set_label(aw_status, TR("Searching the network..."));
}

static void aw_check_cb(lv_event_t *) {
  const char *h = lv_textarea_get_text(aw_ip);
  if (!h[0]) return;
  if (!net_connected()) {
    set_label(aw_status, TR("Connect to WiFi first (WiFi tab)."));
    return;
  }
  lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  net_probe_start(h, lv_textarea_get_text(aw_pass));
  aw_probing = true;
  set_label(aw_status, TR("Asking the device..."));
}

static void aw_back_cb(lv_event_t *) {
  panel_close(aw);
  aw = NULL;
}

static void aw_timer() {
  if (!aw) return;
  if (aw_probing && !net_probe_running()) {
    aw_probing = false;
    FoundWifi f;
    if (net_probe_result(&f)) add_wifi_device(f);
    else set_label(aw_status, TR("No Shelly answered at that address."));
  }
  if (aw_n < 0 && !net_search_running()) {
    aw_n = net_search_results(aw_found, MAX_FOUND);
    lv_obj_clean(aw_list);
    char b[96];
    for (int k = 0; k < aw_n; k++) {
      FoundWifi &f = aw_found[k];
      char extra[24] = "";
      if (f.temps) snprintf(extra, sizeof(extra), ", %u temp.", f.temps);
      snprintf(b, sizeof(b), "%s\n%s  -  %s  -  %u output%s%s%s", f.name, f.host, f.model, f.outputs ? f.outputs : 1,
               f.outputs == 1 || !f.outputs ? "" : "s", extra, f.auth ? "  -  " LV_SYMBOL_EYE_CLOSE " password" : "");
      lv_obj_t *btn = lv_list_add_btn(aw_list, LV_SYMBOL_WIFI, b);
      lv_obj_add_event_cb(btn, aw_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    }
    if (aw_n) set_label(aw_status, TR("Tap a device to add it to the dashboard."));
    else set_label(aw_status, TR("No Shelly found. Try again, or type its address below."));
  }
}

static void open_add_wifi(lv_event_t *) {
  lv_obj_t *body;
  aw = panel_open(TR("Add over WiFi"), &body, aw_back_cb);
  lv_obj_t *r = make_row(body);
  make_btn(r, LV_SYMBOL_REFRESH " Search again", aw_search_cb, NULL);
  aw_status = make_label(body, "", true);
  aw_pass = make_ta(body, TR("Password, if the Shelly has one"), 448);
  lv_textarea_set_password_mode(aw_pass, true);
  lv_textarea_set_max_length(aw_pass, 32);
  aw_list = lv_list_create(body);
  lv_obj_set_size(aw_list, 448, 170);
  lv_obj_set_style_bg_color(aw_list, lv_color_hex(COL_PANEL), 0);
  make_label(body, TR("Or type its address:"), true);
  r = make_row(body);
  aw_ip = make_ta(r, "192.168.1.50", 300);
  aw_check = make_btn(r, TR("Check"), aw_check_cb, NULL);
  aw_search_cb(NULL);
}

/* =====================================================================
   Add over Bluetooth
   ===================================================================== */
static lv_obj_t *ab = NULL, *ab_list, *ab_status, *ab_pass;
static FoundBle ab_found[MAX_FOUND];
static int ab_n = 0;
static uint32_t ab_drawn_hash = 0;

/* Bluetooth devices added (each needs a pairing slot; a 2PM's two buttons share one) */
static int ble_count() {
  int n = 0;
  for (int i = 0; i < MAX_DEV; i++) {
    if (!dev_cfg[i].used || dev_cfg[i].transport != TR_BLE) continue;
    bool first = true;
    for (int j = 0; j < i; j++)
      if (dev_cfg[j].used && dev_cfg[j].transport == TR_BLE && !strcasecmp(dev_cfg[j].mac, dev_cfg[i].mac)) first = false;
    n += first;
  }
  return n;
}

static bool ble_added(const char *mac) {
  for (auto &d : dev_cfg)
    if (d.used && d.transport == TR_BLE && !strcasecmp(d.mac, mac)) return true;
  return false;
}

/* Switch outputs, from the name the Shelly advertises ("ShellyPro4PM-...",
   "ShellyPlus2PM-..."). GUESS: anything else has one; change it under Edit. */
static int ble_outputs(const char *name) {
  if (strcasestr(name, "4PM")) return 4;
  if (strcasestr(name, "Pro3")) return 3;
  if (strcasestr(name, "2PM") || strcasestr(name, "Pro2")) return 2;
  return 1;
}

static void ab_pick_cb(lv_event_t *e) {
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (k < 0 || k >= ab_n) return;
  FoundBle &f = ab_found[k];
  int limit = ble_bond_slots() < MAX_BLE_DEV ? ble_bond_slots() : MAX_BLE_DEV;
  if (ble_added(f.mac)) {
    set_label(ab_status, TR("Already on the dashboard."));
    return;
  }
  if (ble_count() >= limit) {
    char b[160];
    snprintf(b, sizeof(b), TR("Bluetooth devices are limited to %d (pairing slots: %d). See README to raise it."), limit, ble_bond_slots());
    set_label(ab_status, b);
    return;
  }
  int outs = ble_outputs(f.name), added = 0;
  for (int k = 0; k < outs; k++) {
    DevCfg c;
    memset(&c, 0, sizeof(c));
    c.transport = TR_BLE;
    c.gen = 2;
    c.channel = k;
    c.icon = strcasestr(f.name, "plug") ? ICON_PLUG : ICON_POWER;  // "ShellyPlugSG3-..."
    c.addr_type = f.addr_type;
    strlcpy(c.mac, f.mac, sizeof(c.mac));
    strlcpy(c.pass, lv_textarea_get_text(ab_pass), sizeof(c.pass));
    if (outs > 1) snprintf(c.name, sizeof(c.name), "%.18s %d", f.name, k + 1);
    else strlcpy(c.name, f.name, sizeof(c.name));
    if (dev_add(c) >= 0) added++;
  }
  if (added) {
    char b[120];
    snprintf(b, sizeof(b), TR("Added %d button(s) for %s. Pairing now: the first button shows the result."), added, f.name);
    set_label(ab_status, b);
  } else set_label(ab_status, TR("No room on the dashboard."));
  list_dirty = true;
}

static void ab_back_cb(lv_event_t *) {
  ble_search(false);
  panel_close(ab);
  ab = NULL;
}

static void ab_timer() {
  if (!ab) return;
  ab_n = ble_search_results(ab_found, MAX_FOUND);
  /* redraw only when the list changed (names or count), not for every RSSI change */
  uint32_t h = ab_n;
  for (int k = 0; k < ab_n; k++)
    for (const char *p = ab_found[k].mac; *p; p++) h = h * 31 + *p;
  if (h == ab_drawn_hash) return;
  ab_drawn_hash = h;
  lv_obj_clean(ab_list);
  char b[80];
  for (int k = 0; k < ab_n; k++) {
    snprintf(b, sizeof(b), "%s\n%s  (%d dBm)", ab_found[k].name, ab_found[k].mac, ab_found[k].rssi);
    lv_obj_t *btn = lv_list_add_btn(ab_list, LV_SYMBOL_BLUETOOTH, b);
    lv_obj_add_event_cb(btn, ab_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
  }
}

static void open_add_ble(lv_event_t *) {
  ble_start();  // only started when first needed: it costs ~66 kB of internal RAM
  lv_obj_t *body;
  ab = panel_open(TR("Add over Bluetooth"), &body, ab_back_cb);
  make_label(body, TR("On the Shelly (app or its web page): Bluetooth on, RPC over Bluetooth on, then start pairing. It stays in pairing mode for 3 minutes. Shelly devices in range appear below within ~10 s."), true);
  ab_pass = make_ta(body, TR("Password, if the Shelly has one"), 448);
  lv_textarea_set_password_mode(ab_pass, true);
  lv_textarea_set_max_length(ab_pass, 32);
  ab_status = make_label(body, "");
  ab_list = lv_list_create(body);
  lv_obj_set_size(ab_list, 448, 200);
  lv_obj_set_style_bg_color(ab_list, lv_color_hex(COL_PANEL), 0);
  ab_drawn_hash = 1;
  ble_search(true);
}

/* =====================================================================
   Devices tab
   ===================================================================== */
static void dev_row_cb(lv_event_t *e) {
  settings_edit_device((int)(intptr_t)lv_event_get_user_data(e));
}

static void draw_dev_list() {
  list_dirty = false;
  lv_obj_clean(dev_list);
  char b[96];
  int n = 0;
  for (int i = 0; i < MAX_DEV; i++) {
    DevCfg c;
    cfg_lock();
    c = dev_cfg[i];
    cfg_unlock();
    if (!c.used) continue;
    n++;
    snprintf(b, sizeof(b), "%s\n%s %s  -  %s %u", c.name, c.transport == TR_BLE ? LV_SYMBOL_BLUETOOTH : LV_SYMBOL_WIFI,
             c.transport == TR_BLE ? c.mac : c.host, c.kind == KIND_TEMP ? TR("sensor") : TR("output"), c.channel);
    lv_obj_t *btn = lv_list_add_btn(dev_list, NULL, b);
    lv_obj_t *ic = lv_label_create(btn);  // the button's icon, in the icon font
    lv_obj_set_style_text_font(ic, &font_icons_20, 0);
    lv_label_set_text(ic, icon_symbol(c.icon));
    lv_obj_move_to_index(ic, 0);
    lv_obj_add_event_cb(btn, dev_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  if (!n) lv_list_add_text(dev_list, TR("No devices yet"));
}

static void build_devices_tab() {
  column(t_dev);
  lv_obj_t *r = make_row(t_dev);
  make_btn(r, LV_SYMBOL_PLUS " " LV_SYMBOL_WIFI " WiFi", open_add_wifi, NULL);
  make_btn(r, LV_SYMBOL_PLUS " " LV_SYMBOL_BLUETOOTH " Bluetooth", open_add_ble, NULL);
  dev_list = lv_list_create(t_dev);
  lv_obj_set_size(dev_list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(dev_list, lv_color_hex(COL_PANEL), 0);
  make_label(t_dev, TR("Tap a device to rename it, choose its icon, change its place or remove it. On the dashboard: tap switches, press and hold shows details."), true);
}

/* =====================================================================
   WiFi tab
   ===================================================================== */
static lv_obj_t *w_status, *w_ssid, *w_pass, *w_nets;
static char nets[12][33];

static void w_connect_cb(lv_event_t *) {
  strlcpy(settings.ssid, lv_textarea_get_text(w_ssid), sizeof(settings.ssid));
  strlcpy(settings.pass, lv_textarea_get_text(w_pass), sizeof(settings.pass));
  cfg_save_settings();
  lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  net_reconnect();
}

static void w_pick_cb(lv_event_t *e) {
  lv_obj_t *dd = lv_event_get_target(e);
  char b[33];
  lv_dropdown_get_selected_str(dd, b, sizeof(b));
  lv_textarea_set_text(w_ssid, b);
}

static void w_scan_cb(lv_event_t *) {
  set_label(w_status, TR("Searching for networks..."));
  lv_refr_now(NULL);  // show it before the 2-3 s the scan blocks
  int8_t rssi[12];
  int n = net_scan_networks(nets, rssi, 12);
  static char opts[12 * 34];
  opts[0] = 0;
  for (int k = 0; k < n; k++) {
    strlcat(opts, nets[k], sizeof(opts));
    if (k < n - 1) strlcat(opts, "\n", sizeof(opts));
  }
  lv_dropdown_set_options(w_nets, n ? opts : TR("(none found)"));
  lv_obj_clear_flag(w_nets, LV_OBJ_FLAG_HIDDEN);
  set_label(w_status, net_status_text());
}

static void build_wifi_tab() {
  column(t_wifi);
  w_status = make_label(t_wifi, "", false);
  lv_obj_set_style_text_font(w_status, FONT_MID, 0);
  lv_obj_t *r = make_row(t_wifi);
  w_ssid = make_ta(r, TR("Network name"), 290);
  lv_textarea_set_max_length(w_ssid, 32);
  lv_textarea_set_text(w_ssid, settings.ssid);
  make_btn(r, LV_SYMBOL_REFRESH " Scan", w_scan_cb, NULL);
  w_nets = lv_dropdown_create(t_wifi);
  lv_obj_set_width(w_nets, LV_PCT(100));
  lv_dropdown_set_text(w_nets, TR("Pick a network"));
  lv_obj_add_event_cb(w_nets, w_pick_cb, LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_add_flag(w_nets, LV_OBJ_FLAG_HIDDEN);
  w_pass = make_ta(t_wifi, TR("Password"), 420);
  lv_textarea_set_password_mode(w_pass, true);
  lv_textarea_set_max_length(w_pass, 64);
  lv_textarea_set_text(w_pass, settings.pass);
  lv_obj_t *c = make_btn(t_wifi, LV_SYMBOL_OK " Connect", w_connect_cb, NULL);
  lv_obj_set_width(c, LV_PCT(100));
  make_label(t_wifi, TR("The dashboard and the Shelly devices must be on the same network. 2.4 GHz only."), true);
}

/* =====================================================================
   Display tab
   ===================================================================== */
static lv_obj_t *d_info;
static const uint16_t DIM_S[] = { 0, 30, 60, 120, 300, 600 };
static const uint16_t POLLW_S[] = { 2, 5, 10, 30 };
static const uint16_t POLLB_S[] = { 0, 30, 60, 300 };

static int index_of(const uint16_t *a, int n, uint16_t v, int def) {
  for (int k = 0; k < n; k++)
    if (a[k] == v) return k;
  return def;
}

static void d_bright_cb(lv_event_t *e) {
  lv_obj_t *s = lv_event_get_target(e);
  settings.bright = lv_slider_get_value(s);
  set_backlight(settings.bright);
  if (lv_event_get_code(e) == LV_EVENT_RELEASED) cfg_save_settings();  // save once, not while dragging
}

static void d_dimbr_cb(lv_event_t *e) {
  settings.dim_bright = lv_slider_get_value(lv_event_get_target(e));
  if (lv_event_get_code(e) == LV_EVENT_RELEASED) cfg_save_settings();
}

static void d_dd_cb(lv_event_t *e) {
  lv_obj_t *dd = lv_event_get_target(e);
  int which = (int)(intptr_t)lv_event_get_user_data(e);
  uint16_t sel = lv_dropdown_get_selected(dd);
  if (which == 0) settings.dim_after_s = DIM_S[sel];
  else if (which == 1) settings.poll_wifi_s = POLLW_S[sel];
  else settings.poll_ble_s = POLLB_S[sel];
  cfg_save_settings();
}

static void d_sw_cb(lv_event_t *e) {
  lv_obj_t *sw = lv_event_get_target(e);
  bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
  if (lv_event_get_user_data(e)) log_verbose = on;
  else settings.confirm_off_all = on;
  cfg_save_settings();
}

static lv_obj_t *labelled(lv_obj_t *parent, const char *txt) {
  lv_obj_t *r = make_row(parent);
  lv_obj_t *l = lv_label_create(r);
  lv_label_set_text(l, txt);
  lv_obj_set_width(l, 200);
  return r;
}

static void build_display_tab() {
  column(t_disp);
  lv_obj_t *r = labelled(t_disp, TR("Brightness"));
  lv_obj_t *s = lv_slider_create(r);
  lv_slider_set_range(s, 5, 100);
  lv_slider_set_value(s, settings.bright, LV_ANIM_OFF);
  lv_obj_set_width(s, 200);
  lv_obj_add_event_cb(s, d_bright_cb, LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_add_event_cb(s, d_bright_cb, LV_EVENT_RELEASED, NULL);

  r = labelled(t_disp, TR("Dim after"));
  lv_obj_t *dd = lv_dropdown_create(r);
  lv_dropdown_set_options(dd, "Never\n30 s\n1 min\n2 min\n5 min\n10 min");
  lv_dropdown_set_selected(dd, index_of(DIM_S, 6, settings.dim_after_s, 3));
  lv_obj_set_width(dd, 200);
  lv_obj_add_event_cb(dd, d_dd_cb, LV_EVENT_VALUE_CHANGED, (void *)0);

  r = labelled(t_disp, TR("Dimmed brightness"));
  s = lv_slider_create(r);
  lv_slider_set_range(s, 0, 30);
  lv_slider_set_value(s, settings.dim_bright, LV_ANIM_OFF);
  lv_obj_set_width(s, 200);
  lv_obj_add_event_cb(s, d_dimbr_cb, LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_add_event_cb(s, d_dimbr_cb, LV_EVENT_RELEASED, NULL);

  r = labelled(t_disp, TR("Read WiFi devices"));
  dd = lv_dropdown_create(r);
  lv_dropdown_set_options(dd, "every 2 s\nevery 5 s\nevery 10 s\nevery 30 s");
  lv_dropdown_set_selected(dd, index_of(POLLW_S, 4, settings.poll_wifi_s, 1));
  lv_obj_set_width(dd, 200);
  lv_obj_add_event_cb(dd, d_dd_cb, LV_EVENT_VALUE_CHANGED, (void *)1);

  r = labelled(t_disp, TR("Read Bluetooth devices"));
  dd = lv_dropdown_create(r);
  lv_dropdown_set_options(dd, "only on tap\nevery 30 s\nevery minute\nevery 5 min");
  lv_dropdown_set_selected(dd, index_of(POLLB_S, 4, settings.poll_ble_s, 2));
  lv_obj_set_width(dd, 200);
  lv_obj_add_event_cb(dd, d_dd_cb, LV_EVENT_VALUE_CHANGED, (void *)2);

  r = labelled(t_disp, TR("Ask before All off"));
  lv_obj_t *sw = lv_switch_create(r);
  if (settings.confirm_off_all) lv_obj_add_state(sw, LV_STATE_CHECKED);
  lv_obj_add_event_cb(sw, d_sw_cb, LV_EVENT_VALUE_CHANGED, (void *)0);

  r = labelled(t_disp, TR("Serial log"));
  sw = lv_switch_create(r);
  if (log_verbose) lv_obj_add_state(sw, LV_STATE_CHECKED);
  lv_obj_add_event_cb(sw, d_sw_cb, LV_EVENT_VALUE_CHANGED, (void *)1);

  d_info = make_label(t_disp, "", true);
}

/* =====================================================================
   The screen
   ===================================================================== */
static void back_cb(lv_event_t *) {
  ui_show_dashboard();
}

void settings_build(lv_obj_t *s) {
  scr = s;
  lv_obj_t *back = make_btn(scr, LV_SYMBOL_LEFT, back_cb, NULL);
  lv_obj_set_style_bg_color(back, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_pos(back, 8, 8);
  lv_obj_t *t = lv_label_create(scr);
  lv_obj_set_style_text_font(t, FONT_MID, 0);
  lv_label_set_text(t, TR("Settings"));
  lv_obj_set_pos(t, 76, 18);

  tabs = lv_tabview_create(scr, LV_DIR_TOP, 50);
  lv_obj_set_size(tabs, 480, 420);
  lv_obj_set_pos(tabs, 0, 60);
  lv_obj_set_style_bg_color(tabs, lv_color_hex(COL_BG), 0);
  lv_obj_t *tb = lv_tabview_get_tab_btns(tabs);
  lv_obj_set_style_bg_color(tb, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_style_text_color(tb, lv_color_hex(COL_TEXT), 0);
  lv_obj_set_style_text_font(tb, FONT_UI, 0);
  t_dev = lv_tabview_add_tab(tabs, TR("Devices"));
  t_wifi = lv_tabview_add_tab(tabs, TR("WiFi"));
  t_disp = lv_tabview_add_tab(tabs, TR("Display"));
  /* swiping between tabs fights with sliders and lists: tabs are tapped instead */
  lv_obj_clear_flag(lv_tabview_get_content(tabs), LV_OBJ_FLAG_SCROLLABLE);

  build_devices_tab();
  build_wifi_tab();
  build_display_tab();

  kb = lv_keyboard_create(scr);
  lv_obj_set_size(kb, 480, 200);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(kb, kb_cb, LV_EVENT_ALL, NULL);
}

/* also used by the screenshot tool */
void settings_show_tab(int t) {
  lv_tabview_set_act(tabs, t, LV_ANIM_OFF);
}
void settings_open_add(bool ble) {
  if (ble) open_add_ble(NULL);
  else open_add_wifi(NULL);
}

void settings_on_show() {
  list_dirty = true;
  settings_timer();
}

void settings_on_hide() {
  if (ab) ab_back_cb(NULL);
  if (aw) aw_back_cb(NULL);
  if (ed) ed_back_cb(NULL);
  lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
}

void settings_timer() {
  if (list_dirty) draw_dev_list();
  aw_timer();
  ab_timer();
  set_label(w_status, net_status_text());
  char b[200];
  snprintf(b, sizeof(b), "%s %s\nFree RAM: internal %u kB (largest block %u kB), PSRAM %u kB\nBluetooth pairings: %d of %d",
           FW_NAME, FW_VERSION, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), ble_bonds_used(), ble_bond_slots());
  set_label(d_info, b);
}
