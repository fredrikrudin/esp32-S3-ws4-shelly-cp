// esp32-S3-ws4-shelly-cp v0.3.0
/*
 * esp32-S3-ws4-shelly-cp
 * A touch dashboard for Shelly devices on the Waveshare ESP32-S3-Touch-LCD-4 (V4,
 * CH32V003 IO expander, 480x480). Big buttons switch Shelly outputs over WiFi
 * (local HTTP, no cloud) or Bluetooth (BLE RPC).
 *
 * See README.md for libraries, Arduino IDE settings and how to add devices.
 * Display, touch and the Bluetooth Shelly code come from esp32-s3-ws4-caravan-mini-shelly.
 *
 * Copyright (c) 2026 Fredrik Rudin
 * Licensed under CC BY-NC 4.0 (non-commercial use only), see LICENSE.md.
 * Icons: Font Awesome Free (CC BY 4.0), see font_icons.c.
 * Written with the help of Claude, an AI model by Anthropic.
 */

#include "app.h"

void setup() {
  USBSerial.begin(115200);
  delay(200);
  logf("%s %s starting. Internal heap %u", FW_NAME, FW_VERSION, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

  cfg_load();
  board_init();  // IO expander, touch, display, LVGL
  set_backlight(0);
#if defined(BOARD_HAS_PSRAM)
  logf("LVGL pool %u kB (PSRAM)", (unsigned)(LV_MEM_SIZE / 1024));
#else
  log_fault("No PSRAM: set Tools -> PSRAM -> OPI PSRAM, or the UI will run out of memory");
#endif
  dev_begin();
  ui_build();
  lv_timer_handler();  // draw once before the light comes on
  set_backlight(settings.bright);
  logf("Internal heap after UI: %u", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

  /* WiFi first: its buffers must be in DMA-capable internal RAM, and Bluetooth
     would otherwise take that memory before WiFi gets a chance (BOARD_NOTES). */
  net_start();
  http_start();
  logf("Internal heap after WiFi init: %u", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

  /* Bluetooth costs ~66 kB of internal RAM: only started when a Bluetooth
     device has been added (or later, when the Bluetooth search is opened) */
  if (dev_has_ble()) ble_start();

  logf("Setup done. Internal heap free %u, largest block %u", heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
       heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void loop() {
  ble_watch();
  ui_service();
  lv_timer_handler();
  delay(5);
}
