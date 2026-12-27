<!-- esp32-S3-ws4-shelly-cp v0.3.0 -->
# Changelog

## 0.3.0 (2026-12-27)

- Shelly passwords: Gen2/3/4 over WiFi (SHA-256 digest in the Authorization header) and over
  Bluetooth ("auth" object in the RPC call); Gen1 over WiFi (basic authentication). The user is
  always admin. The last challenge is kept per device, so a request normally needs no extra round trip
- Password field under Edit, and on both Add panels; a found device with a password is asked
  again with it, so its outputs and sensors are listed; "Wrong password" when it is refused
- Buttons saved by 0.2.0 are carried over (new key "dev3")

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
