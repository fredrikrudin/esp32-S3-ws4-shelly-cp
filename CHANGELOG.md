<!-- esp32-S3-ws4-shelly-cp v0.2.0 -->
# Changelog

## 0.2.0 (2026-12-17)

- Temperature: each switch shows the Shelly's own temperature; Add-on temperature sensors
  (Temperature.GetStatus, ids 100-104) become buttons of their own; a tap reads them
- Pro PM and multi-output switches: one button per output, also when added over Bluetooth
  (from the advertised name: 2PM, Pro 3, 4PM); energy counter in the details
- Bluetooth: all buttons on the same Shelly are served in one connection, not one each
- Plugs get the plug icon when added; new thermometer icon
- Saved button list key is now "dev2" (0.1.0 lists are not carried over)
- Renamed esp32-S3-ws4-shelly-cp for its repository; README in the same layout as the caravan projects

## 0.1.0 (2026-12-17)

First version, compiled but not yet run on the board.

- Dashboard with up to 12 buttons (2 pages of 6): tap switches, press and hold shows details
- Shelly over WiFi: Gen2+ (RPC over HTTP) and Gen1 (`/relay`), found by mDNS or typed address
- Shelly over Bluetooth: BLE RPC with pairing, from esp32-s3-ws4-caravan-mini-shelly 1.1.0
- All off, clock, screen dimming, WiFi setup with network scan, per-button name, icon, output and order
- Screenshot tool (`tools/screenshots`) that renders the real UI code on a PC
