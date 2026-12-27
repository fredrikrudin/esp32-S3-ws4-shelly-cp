<!-- esp32-S3-ws4-shelly-cp v0.3.0 -->
# esp32-S3-ws4-shelly-cp

**Version 0.3.0 - EXPERIMENTAL, not yet tested on the board.** A touch control panel for
Shelly devices: big buttons that switch Shelly plugs, relays and Pro PM outputs over **WiFi**
(plain HTTP on your own network, no cloud) or **Bluetooth** (Shelly's BLE RPC), with power,
energy and temperature. What changed is in [CHANGELOG.md](CHANGELOG.md).

[![CC BY-NC 4.0](https://img.shields.io/badge/License-CC%20BY--NC%204.0-lightgrey.svg)](LICENSE.md) Free for non-commercial use - see [License](#license). Written with the help of Claude (Anthropic's AI).

See **[BOARD_NOTES.md](BOARD_NOTES.md)** for hard-won notes about this board: SD card wiring, memory limits, LVGL 8 pitfalls and the BLE protocols used here.


Control panel for the **Waveshare ESP32-S3-Touch-LCD-4 (V4)**, the 480×480 touch board with the CH32V003 IO expander. Built with Arduino and LVGL 8.

The display, touch and Bluetooth code come from
[esp32-s3-ws4-caravan-mini-shelly](https://github.com/fredrikrudin/esp32-S3-ws4-caravan-mini),
where switching Shelly devices over Bluetooth was first worked out; see
[Shelly over Bluetooth](#shelly-over-bluetooth) for what was learned there.

## Screens

| | |
|---|---|
| ![Dashboard](screen-dashboard.png) | ![Details](screen-details.png) |
| **Dashboard** – a button per Shelly output: amber with its power when on, grey when off, red outline when it can't be reached. Clock, WiFi and Bluetooth at the top, All off and Settings top right | **Details** – press and hold a button: power, voltage, current, energy, the device's own temperature, when it was read and the last result |
| ![Page 2](screen-dashboard-page2.png) | ![First start](screen-first-start.png) |
| **Page 2** – swipe sideways; a temperature sensor shows °C | **First start** – no buttons yet |
| ![Settings: Devices](screen-settings-devices.png) | ![Edit](screen-edit.png) |
| **Settings → Devices** – every button, with how it is reached | **Edit** – name, icon, output or sensor, password, address, order, remove |
| ![Add over WiFi](screen-add-wifi.png) | ![Add over Bluetooth](screen-add-bluetooth.png) |
| **Add over WiFi** – Shelly devices found on the network, with outputs and sensors; or type an address | **Add over Bluetooth** – Shelly devices in range, and how to put one in pairing mode |
| ![Settings: WiFi](screen-settings-wifi.png) | ![Settings: Display](screen-settings-display.png) |
| **Settings → WiFi** – scan, pick, password, connect | **Settings → Display** – brightness, dimming, how often devices are read, All off confirmation, serial log, free memory |

*Screenshots rendered by the firmware's own UI code with LVGL on a PC, with example data
(`tools/screenshots`).*

## Features

- **Up to 12 buttons**, 6 to a page; swipe sideways for the second page.
- **Tap** switches. The button changes at once and gets a thin outline until the Shelly
  confirms; if the Shelly doesn't answer, it goes back and says why.
- **Press and hold** shows the details and buttons to read now or edit.
- **Power and energy** on metering devices (Plug S, PM models), **temperature** on every
  switch that reports its own (Plus, Pro, Plug S Gen3), and **Add-on temperature sensors** as
  buttons of their own (a tap reads them).
- **All off** in the header switches every button off (asks first; can be turned off).
- **Clock** in the header once the time is known (NTP over WiFi, Swedish time zone for now).
- **The screen dims** after 2 minutes without a touch (adjustable). The tap that wakes it
  doesn't switch anything.

### Shelly devices

| | WiFi | Bluetooth |
|---|---|---|
| Gen2, Gen3, Gen4 (Plus, Pro, Plug S Gen3 ...) | Yes (`/rpc/Switch.Set`, `Switch.GetStatus`) | Yes (BLE RPC, after pairing) |
| Pro 1PM, 2PM, 3, 4PM; Plus 1/1PM/2PM | Yes, a button per output | Yes, a button per output, all read in one connection |
| Gen1 (Shelly 1, 1PM, 2.5, Plug S ...) | Yes (`/relay/N`, `/status`) | No (Gen1 has no Bluetooth control) |
| Temperature sensors on a Plus/Pro Add-on (`temperature:100`-`104`) | Yes, a button each | Yes (change the button to a sensor under Edit) |
| H&T and other battery sensors | **No**: they sleep and don't answer requests | **No** |
| Devices with a password (user admin) | Yes: Gen2/3/4 SHA-256 digest, Gen1 basic | Yes: Gen2/3/4 digest |
| Dimmers, RGBW, covers | **Not yet** (switch outputs only) | **Not yet** |

**WiFi** is the better choice when the Shelly is on your network: a read takes a few tens of
milliseconds, so the buttons follow changes made elsewhere (the Shelly app, a wall switch)
within about 5 seconds. **Bluetooth** suits places without a network (caravan, boat), but each
read is a connection of 2-4 seconds, so Bluetooth devices are read once a minute while the
screen is lit, and not at all while it is dimmed (adjustable).

## Shelly over Bluetooth

What went wrong in the caravan firmware, and what is done here instead:

- **No session is kept open.** Each request is one short connection (2-4 s), then closed. All
  buttons on the same Shelly are served in that one connection.
- **Nothing is polled hard.** Once a minute while the screen is lit, never while it is dimmed,
  at once on a tap; after failures the next read waits longer.
- **Pairing slots.** NimBLE-Arduino keeps 3 pairings by default and each Bluetooth Shelly needs
  one; a fourth pushes the oldest out, which then pairs again and pushes out the next.
  Open `Arduino/libraries/NimBLE-Arduino/src/nimconfig.h` and set

  ```c
  #define CONFIG_BT_NIMBLE_MAX_BONDS 8
  ```

  (again after every library update). The compiler warns while it is lower, and the display
  won't add more Bluetooth devices than there are slots.
- **A scan and a connection never overlap** (scanning only while Add over Bluetooth is open).
- **A link that stops answering** without dropping is cut after 30 s.
- **No connection with internal RAM low**; found services are freed after every connection.
- **A pairing lost on the Shelly's side** (reset) is removed here and made again, while the
  Shelly is in pairing mode.
- **Bluetooth only starts when needed** (a Bluetooth device added, or the search opened): it
  costs about 66 kB of internal RAM.

## Getting started

1. Install the libraries and set the Arduino IDE options listed below.
2. For Bluetooth devices, set the pairing slots in `nimconfig.h` (see [above](#shelly-over-bluetooth)).
3. Open `esp32-S3-ws4-shelly-cp.ino` and upload.
4. On the board, open **⚙ Settings**:
   - **WiFi:** tap Scan, pick your network, enter the password, tap Connect.
   - **Devices → + WiFi:** the network is searched and every Shelly found is listed with its
     outputs and sensors. Tap one: a button is added per output and sensor. If nothing is found
     (some mesh routers block mDNS), type the Shelly's IP address and tap Check. Give each Shelly
     a fixed address in your router (DHCP reservation).
   - **Devices → + Bluetooth:** on the Shelly (app or its web page) switch on Bluetooth and RPC
     over Bluetooth and start pairing (3 minutes). Type its password if it has one, then tap it
     in the list when it appears; it is paired at once.
   - **Passwords:** a Shelly with a password (user admin) is added with the password typed on the
     Add panel; change it later under Edit.
   - **Devices → (a device):** name, icon, output, order.

The Serial Monitor (115200 baud) shows startup, free memory and every switch and failure;
switch it off under Settings → Display → Serial log.

## Version numbers

The version is `FW_VERSION` in `app.h`. It is shown under Settings → Display and in the first
log line, and every file carries it on its first line as a comment
(`// esp32-S3-ws4-shelly-cp v0.3.0`). Every change gets an entry in [CHANGELOG.md](CHANGELOG.md).

## Files

Everything is in one flat folder. `app.h` holds the shared configuration, data types and declarations; each `.cpp` file is one module.

| File | Contents |
|---|---|
| `esp32-S3-ws4-shelly-cp.ino` | Start-up order (display, WiFi, then Bluetooth) and the loop |
| `app.h` | Limits, colours, data types and declarations |
| `board.cpp` | Display, touch, backlight (unchanged from the caravan firmware) |
| `devices.cpp` | The buttons' state and the requests waiting for the two workers |
| `shelly_http.cpp` | The WiFi worker: HTTP to Gen1 and Gen2+ devices |
| `shelly_ble.cpp` | The Bluetooth worker (BLE RPC, pairing) and the Bluetooth search |
| `net.cpp` | WiFi, the clock, the mDNS search and asking a device what it is |
| `auth.cpp` | Shelly passwords: SHA-256 digest authentication (Gen2/3/4) |
| `config.cpp` | Settings and buttons in flash, logging |
| `ui.cpp` | The dashboard, details popup and screen dimming |
| `ui_settings.cpp` | Settings: devices, WiFi, display |
| `font_latin1.c`, `font_icons.c` | Å Ä Ö and the other Latin-1 letters; the button icons |
| `lv_conf.example.h` | The shared `lv_conf.h` (copy to `<Arduino>/libraries/lv_conf.h`) |
| `tools/screenshots/` | Renders the screens on a PC with the firmware's own UI code |

As in the caravan firmware, **one thread owns the screen**: every LVGL call is in the loop
task. The two workers only talk to devices and write results under a mutex; the UI turns taps
into requests and a timer draws what the workers found out.

## Libraries

- **lvgl 8.4** with `lv_conf.example.h` from this folder copied to `<Arduino>/libraries/lv_conf.h`
  (it is shared by every sketch on the machine; see BOARD_NOTES)
- **GFX Library for Arduino 1.6 or later** (built here with 1.6.0)
- **SensorLib** and **WS_CH32_IO**: the versions bundled with Waveshare's ESP32-S3-Touch-LCD-4 examples
- **NimBLE-Arduino** by h2zero, 2.x (built here with 2.3.6), with `CONFIG_BT_NIMBLE_MAX_BONDS 8`

ArduinoJson isn't needed.

## Arduino IDE settings

The sketch folder must be named **esp32-S3-ws4-shelly-cp**, like the `.ino` file. A clone gets
that name (apart from case, which the IDE accepts on macOS and Windows); a ZIP from GitHub
unpacks as `esp32-S3-ws4-shelly-cp-main`, so rename that folder.

- Board: **ESP32S3 Dev Module**, ESP32 core 3.x (built here with 3.3.5)
- **PSRAM: OPI PSRAM**
- **Flash Size: 16MB**, **Partition Scheme: 16M Flash (3MB APP/9.9MB FATFS)** or another with an app
  partition of at least 2 MB. The firmware is about 1.7 MB, too big for the default 1.2 MB.
- **Erase All Flash Before Sketch Upload: Disabled**, or every upload forgets the WiFi and the buttons

## Troubleshooting

| Problem | Likely cause |
|---|---|
| Settings are gone after an upload | *Erase All Flash Before Sketch Upload* is enabled |
| Sketch too big | Partition scheme: choose one with a 3 MB app |
| A WiFi button shows "Not reachable" | The Shelly's IP address changed: give it a fixed one in the router, then fix the address under Edit |
| "Password protected: enter it under Edit" | The Shelly has a password: Settings → Devices → the device → Password |
| "Wrong password" | The password under Edit doesn't match the Shelly's (the user name is always admin) |
| A Bluetooth button shows "Not paired" | Put the Shelly in pairing mode (app → Bluetooth → pair), then tap the button |
| Bluetooth devices pair, then lose their pairing one after another | `CONFIG_BT_NIMBLE_MAX_BONDS` is still 3 (see [Shelly over Bluetooth](#shelly-over-bluetooth)) |
| Nothing found under Add over WiFi | mDNS blocked by the router: type the IP address instead |
| Image shifted down | The RGB panel lost sync; press reset (see BOARD_NOTES) |

## Known gaps

- Not tested on the board yet; compiled against ESP32 core 3.3.5, LVGL 8.4.0, GFX Library 1.6.0,
  NimBLE-Arduino 2.3.6, SensorLib 0.5.2 and Waveshare's WS_CH32_IO.
- Switch outputs and Add-on temperature sensors only: no dimmers, lights, covers, H&T or BLU sensors.
- A WiFi device is found by the address it was added with; it isn't looked up again if it changes.
- English only. The text is marked for translation (`TR()`), as in the caravan firmware.
- No web page.

## License

Copyright (c) 2026 Fredrik Rudin. Licensed under
[Creative Commons Attribution-NonCommercial 4.0 International (CC BY-NC 4.0)](https://creativecommons.org/licenses/by-nc/4.0/):
you may use, share and change it for non-commercial purposes, with credit to the author.
Selling it, or devices running it, needs the author's permission. Details and the
third-party licenses are in [LICENSE.md](LICENSE.md).

This code was written with the help of **Claude**, an AI model by
[Anthropic](https://www.anthropic.com), under the author's direction. Testing on the
real hardware by the author is still to come.
