# Changelog

## 0.1.9
* README: screenshots of the web page (amplifiers tab with one amp transmitting and one idle, CAT console),
  rendered from `web/index.html` with mocked data.
* README: *Wiring the 3.5 mm CAT jack* section with a tip/ring/sleeve table and wiring diagrams
  (`docs/images/wiring-*.svg`) for the ESP32 DevKit (2 amps), Olimex ESP32-POE (2 amps) and ESP32-S3 (3 amps).
  Pinout: tip = amp TX (PB10), ring = amp RX (PB11), sleeve = GND.
* Web page: narrow screens (phones) work: the tabs move under the title and scroll sideways, the cards
  use the full width, and the CAT TX timeout / LCD light / power off row wraps instead of running off the card.

## 0.1.8
* Web page works behind a reverse proxy under a sub-path (e.g. `https://example.org/xpa/`): all API, upload and
  WebSocket URLs are relative now, and the page adds a missing trailing slash (`/xpa` -> `/xpa/`) itself.
* README: *Behind a reverse proxy* section with an nginx example (prefix stripping, WebSocket upgrade, long read
  timeout, basic auth pass-through, unbuffered firmware uploads).

## 0.1.7
* CAT protocol 0.2.8: fan PWM (`FP`) and fan tacho (`FR`) are polled every second and shown on the web page
  (`fan` in the state: duty in %, raw compare value, RPM, tacho pulses per second); LCD backlight (`BL`) as
  set field `backlight` (REST, WebSocket, MQTT `set/backlight`) and a button on the web page. Home Assistant
  discovery adds fan PWM and fan speed sensors and a backlight switch. Older amp firmware that answers `?;`
  is simply not polled for these.
* Amplifier firmware update: new **XPA firmware** tab and `/api/flash` API. The `.xgf` file is kept in the spare
  OTA partition and sent to the amp's bootloader with XMODEM-1K over the CAT port, with progress on the web page.
  The CAT driver pauses that port meanwhile; port setting changes wait until the transfer has ended.
  The bridge enters the amp's update mode over CAT with `UP1` and the amp's challenge token (CAT protocol 0.3.2;
  optional: by hand with PA + BAND works
  too). The page warns that this erases the amp's firmware, and after a failed upload says to enter update mode by hand.
* Web page: only amps enabled in the settings are shown (cards, CAT console and firmware update pickers);
  saving the settings pushes the new state at once.
* `tools/flasher_test/run.sh`: host test of the update sender against the emulator.
* Emulator: `FP`, `FR`, `BL`, `fan stuck|ok`, and the bootloader's XMODEM-1K receiver (`boot`, `--boot`, `--fw-out`).

## 0.1.6
* WiFi: scan all channels and join the strongest access point for the SSID (also on reconnect).
* WiFi: reconnect restarts the station in two steps (disconnect, begin 1 s later), so a retry no longer
  cancels itself; the 0.1.5 power-save change is reverted.
* Setup access point opens after 60 s at boot when WiFi is configured (20 s without), 2 min after a lost connection.
* MQTT: a state publish that fails (TCP send buffer full) is retried instead of dropped.
* Console: `scan` / `wifi scan` lists access points with channel, signal and security type; the connect
  message shows BSSID, channel and signal.
* License: GPL-3.0-or-later.

## 0.1.5
* Firmware update over the network works: `/api/update` was swallowed by the `/api` handler.
* WiFi reconnect watchdog (the core gives up after one retry for some disconnect reasons).
* All header files moved to `include/`.

## 0.1.4
* Web page: the Tune button stays usable while the amp is keyed.

## 0.1.3
* Web page: WebSocket login by token, so Chrome (which sends no basic auth on the WebSocket) shows the
  amplifiers and the CAT console.

## 0.1.2
* MQTT: retained commands found on the broker at connect are ignored and cleared.

## 0.1.1
* Network keying: `TX1` keys, `TX0` releases; the bridge repeats `TX1` before the amp's `TO` timeout runs out.
* Amp 1 on the DevKit moved to GPIO18/19 (GPIO26 kept the board from booting); `port` console command.

## 0.1.0
* First version: CAT driver for 2 amps (3 on ESP32-S3), web frontend, REST and WebSocket API, MQTT with
  optional Home Assistant discovery, firmware update, XPA125B emulator and network test script.
