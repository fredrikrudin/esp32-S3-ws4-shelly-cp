// esp32-S3-ws4-shelly-cp v0.3.0
/*
 * esp32-S3-ws4-shelly-cp - shared declarations
 *
 * A touch dashboard for Shelly devices on the Waveshare ESP32-S3-Touch-LCD-4 (V4).
 * Each button switches one Shelly output, over WiFi (HTTP RPC on the local network)
 * or over Bluetooth (BLE RPC), whichever the device is set up for.
 *
 * Threads (as in the caravan firmware, see BOARD_NOTES.md):
 *   - loop() owns the screen: every LVGL call happens there.
 *   - the WiFi worker (shelly_http.cpp) and the Bluetooth worker (shelly_ble.cpp)
 *     only talk to devices and write results into dev_state[] under a mutex.
 *   - the UI turns taps into requests (dev_set / dev_refresh) and its timers copy
 *     dev_state[] to draw it.
 */
#pragma once

#include <Arduino.h>
#include <lvgl.h>
#include <Preferences.h>
#include "esp_heap_caps.h"

#define FW_NAME "esp32-S3-ws4-shelly-cp"
#define FW_VERSION "0.3.0"

/* USB serial on this board (HWCDC, defined in board.cpp) */
#include "HWCDC.h"
extern HWCDC USBSerial;

/* ---------- limits ---------- */
#define MAX_DEV 12           // buttons on the dashboard (2 pages of 6)
#define TILES_PER_PAGE 6     // 2 columns x 3 rows
#define MAX_BLE_DEV 5        // Bluetooth devices: each needs a pairing slot (see README)
#define MAX_FOUND 12         // devices found by a search (Add device)

/* ---------- text: English only for now; TR() marks what a translation would cover ---------- */
#define TR(s) (s)

/* ---------- fonts: Latin-1 letters (å ä ö ...) on top of the built-in Montserrat ---------- */
extern const lv_font_t font_latin1_14, font_latin1_16, font_latin1_20, font_latin1_28;
#define FONT_SMALL (&font_latin1_14)
#define FONT_UI (&font_latin1_16)
#define FONT_MID (&font_latin1_20)
#define FONT_BIG (&font_latin1_28)
extern const lv_font_t font_icons_20, font_icons_36;  // font_icons.c (Font Awesome Free)

/* ---------- colours ---------- */
#define COL_BG 0x15171A
#define COL_PANEL 0x22262B
#define COL_TILE_OFF 0x2C3137
#define COL_TILE_ON 0xE0A030   // warm amber: "something is on"
#define COL_TEXT 0xECEFF1
#define COL_GREY 0x9AA3AD
#define COL_DARK_TEXT 0x1A1A1A
#define COL_ACCENT 0x3A8DDE
#define COL_ERR 0xE05555
#define COL_OK 0x5CD685

/* ---------- logging ---------- */
void logf(const char *fmt, ...);       // everything (Serial, when the monitor is on)
void log_fault(const char *fmt, ...);  // always printed
extern bool log_verbose;

/* ---------- devices ---------- */
enum Transport : uint8_t { TR_WIFI = 0, TR_BLE = 1 };

enum TileIcon : uint8_t { ICON_POWER = 0, ICON_LIGHT, ICON_PLUG, ICON_HEAT, ICON_FAN, ICON_WATER, ICON_COOL, ICON_TV, ICON_COFFEE, ICON_BATTERY, ICON_TEMP, ICON_COUNT };

/* What a dashboard button is */
enum DevKind : uint8_t { KIND_SWITCH = 0, KIND_TEMP = 1 };

/* One dashboard button = one output (switch id) of one Shelly.
   Saved to flash as one blob (key "dev3"; config.cpp carries "dev2" lists over). */
struct DevCfg {
  bool used;
  uint8_t transport;   // Transport
  uint8_t gen;         // 1 = Gen1 (HTTP /relay/N), 2 = Gen2 and later (RPC). Bluetooth is always 2+.
  uint8_t channel;     // switch id (0 for single-output devices), or temperature component id
                       // (100-104: sensors on a Plus/Pro Add-on)
  uint8_t kind;        // DevKind
  uint8_t icon;        // TileIcon
  uint8_t addr_type;   // Bluetooth address type
  char name[24];       // shown on the button (UTF-8)
  char host[40];       // WiFi: IP address or host name (e.g. "shellyplugs-a1b2c3.local")
  char mac[18];        // Bluetooth: address "aa:bb:cc:dd:ee:ff"
  char pass[33];       // the Shelly's password (user admin), "" = none
};

/* Live state of one button (under the state mutex, devices.cpp) */
struct DevState {
  bool valid;          // on/off is known
  bool on;
  bool busy;           // a request is being carried out
  int8_t pending;      // -1 nothing, 0/1: switch requested, not confirmed yet
  bool has_power;
  float power, voltage, current;  // NAN when the device doesn't measure it
  float temp_c;        // switch: the device's own temperature; sensor: its reading (NAN = none)
  float energy_wh;     // switch: energy counter since the device was reset (NAN = none)
  uint8_t fails;       // failures in a row
  uint32_t updated;    // millis() of the last good reading
  char status[48];     // last result, in words
};

extern DevCfg dev_cfg[MAX_DEV];  // changed only by the UI (loop task), under cfg_lock()

void cfg_lock();
void cfg_unlock();

/* devices.cpp: requests and state, shared by the UI and the two workers */
void dev_begin();
void dev_get(int i, DevState *out);
void dev_set(int i, bool on);       // switch (queued; the worker for its transport does it)
void dev_toggle(int i);
void dev_refresh(int i);            // read now (-1 = every device)
void dev_all_off();                 // every button that is on
int dev_count();
int dev_add(const DevCfg &c);       // first free place, or -1; saves
void dev_remove(int i);             // saves
void dev_move(int i, int dir);      // -1 earlier, +1 later on the dashboard; saves
void dev_changed(int i);            // its settings changed (name, icon ...): saves
bool dev_has_ble();                 // any Bluetooth device added

/* for the workers */
bool dev_take_request(uint8_t transport, int *idx, int *set);  // next switch or read asked for
/* Bluetooth: another button on the same Shelly as button i, not in done (bit per button),
   with its pending switch (set) or -1; it counts as read for this round */
bool dev_take_sibling(int i, uint32_t done, int *j, int *set);
void dev_note_busy(int i, bool busy);
void dev_note_ok(int i, bool on, float power, float voltage, float current);
void dev_note_fail(int i, const char *why);
void dev_note_extra(int i, float temp_c, float energy_wh);  // before dev_note_ok
void dev_note_status(int i, const char *txt);
uint32_t dev_last_try(int i);
void dev_wake_worker(uint8_t transport);
void dev_register_worker(uint8_t transport, TaskHandle_t t);
extern volatile bool ui_awake;      // the screen is lit (ui.cpp); polling slows down while dimmed

/* config.cpp (Preferences namespace "shdash") */
struct Settings {
  char ssid[33];
  char pass[65];
  char tz[48];          // POSIX TZ string
  uint8_t bright;       // %
  uint8_t dim_bright;   // % while dimmed (0 = off)
  uint16_t dim_after_s; // 0 = never
  uint16_t poll_wifi_s; // WiFi devices: how often to read (while the dashboard shows)
  uint16_t poll_ble_s;  // Bluetooth devices: how often to read (while the dashboard shows)
  bool confirm_off_all; // ask before "All off"
};
extern Settings settings;
void cfg_load();
void cfg_save_settings();
void cfg_save_devices();

/* board.cpp */
void board_init();
void set_backlight(uint8_t pct);

/* net.cpp: WiFi, clock, mDNS search */
void net_start();                   // after board_init, before ble_start
bool net_connected();
const char *net_status_text();      // "Connected (192.168.1.20)", "Wrong password" ...
void net_reconnect();               // settings.ssid/pass changed
int net_scan_networks(char names[][33], int8_t *rssi, int max);  // blocking, ~2-3 s
bool net_time_ok();
/* mDNS search for Shelly devices on the network, in the network task */
struct FoundWifi {
  char name[32];   // device id or host name, e.g. "shellyplus1pm-a1b2c3"
  char host[40];   // IP address
  char model[24];  // "PlusPlugS", "SHSW-1" ...
  uint8_t gen;     // 1 or 2 (2 = Gen2 or later); 0 = not asked yet
  uint8_t outputs; // switch outputs found (0 = unknown)
  uint8_t temps;   // temperature sensors found (Add-on)
  uint8_t temp_ids[5];
  bool auth;       // password protected
  bool pass_wrong; // a password was given and refused
};
void net_search_start();            // starts a search (results come in over 3-6 s)
bool net_search_running();
int net_search_results(FoundWifi *out, int max);
void net_probe_start(const char *host, const char *pass = "");  // ask a device what it is (manual address, or with its password)
bool net_probe_running();
bool net_probe_result(FoundWifi *out);   // false: no Shelly answered

/* shelly_http.cpp: the WiFi worker, and plain HTTP GET for net.cpp */
void http_start();
/* GET http://host/path into buf (terminated). Returns the HTTP status, or a negative HTTPClient error.
   With a password: SHA-256 digest (Gen2+), or basic authentication as admin (gen 1). */
int http_get(const char *host, const char *path, char *buf, size_t cap, uint16_t timeout_ms,
             const char *pass = nullptr, uint8_t gen = 2);

/* auth.cpp: Shelly Gen2+ digest authentication */
struct DigestChallenge {
  bool valid;
  char realm[48];
  char nonce[64];
  uint32_t nc;  // requests answered with this nonce so far
};
struct DigestAnswer {
  char nc[9], cnonce[17], response[65];
};
bool digest_parse(const char *src, DigestChallenge &ch);  // from a WWW-Authenticate header or a 401 RPC error
void digest_answer(const char *pass, DigestChallenge &ch, const char *ha2_input, DigestAnswer &out);
bool auth_cache_get(const char *key, DigestChallenge &ch);  // key: host or Bluetooth address
void auth_cache_put(const char *key, const DigestChallenge &ch);

/* shelly_ble.cpp: the Bluetooth worker, and the Bluetooth search */
struct FoundBle {
  char name[28];
  char mac[18];
  uint8_t addr_type;
  int rssi;
  uint32_t last_seen;
};
void ble_start();                   // initialises NimBLE (after WiFi) and the worker
void ble_watch();                   // from loop(): drops a connection that has stopped moving
void ble_search(bool on);           // scanning for Shelly devices (Add device screen open)
int ble_search_results(FoundBle *out, int max);
int ble_bond_slots();
int ble_bonds_used();
void ble_forget(const char *mac, uint8_t addr_type);

/* ui.cpp, ui_settings.cpp */
void ui_build();
void ui_service();                  // from loop(): screen dimming
void ui_show_dashboard();
void ui_show_settings();
void settings_build(lv_obj_t *scr);
void settings_on_show();
void settings_timer();              // once a second while Settings shows
extern lv_obj_t *scr_dash, *scr_settings;
void dash_rebuild();
void settings_on_hide();
void settings_edit_device(int i);
void ui_open_details(int i);        // the details popup (press and hold)
void settings_show_tab(int t);      // 0 Devices, 1 WiFi, 2 Display
void settings_open_add(bool ble);

/* helpers (ui.cpp) */
void set_label(lv_obj_t *l, const char *txt);  // only when the text changes
lv_obj_t *make_btn(lv_obj_t *parent, const char *txt, lv_event_cb_t cb, void *user);
const char *icon_symbol(uint8_t icon);
const char *icon_name(uint8_t icon);
void ui_ago(char *b, size_t n, uint32_t ms);
