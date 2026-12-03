# Changelog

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
