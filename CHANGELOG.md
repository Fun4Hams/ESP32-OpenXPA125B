# Changelog

## 1.1.1
* MQTT could stay disconnected after a WiFi outage until a reboot (`connect failed (state -2)`), because the bridge
  could no longer look up the broker's name. Both likely causes are handled: no DNS server after reconnecting (the bridge then
  uses the last working one, or the router), and a lookup that hangs in the ESP32 network library and blocks every later
  one (lookups now run inside the network task). Also for radio links over TCP.
* `/api/info` has `dns`, the DNS server in use.
* If the lookup still fails, the bridge uses the last address the broker was reached at.
* An MQTT name lookup no longer holds up the main loop, which also talks to the amplifiers.
* The MQTT status says what failed (lookup, connection or login) and counts the failed attempts.
* The connection is made again if sending `online` or a command subscription fails.
* `tools/mqtt_test/run.sh`: host test of the MQTT reconnect. Also tested on a real bridge (ESP32 DevKit): MQTT came back
  by itself after a WiFi outage long enough to open the setup access point.

## 1.1.0
* **Live tuner switching:** with *Live* on in the tuner panel, every change of L, C or the capacitor side switches the
  relays at once, without storing, and the panel shows *SWR out*. *Store and use* saves the setting; *Discard* or a band
  change goes back to the stored one. Needs OpenXPA125B 1.1.0 (CAT command `AP`). With older firmware the panel works
  as before.
* `atuLive` in the amp state and as set field (REST, WebSocket, MQTT `set/atuLive`).
* Fixed: *Hold to transmit* did not send `TX0` when the page lost the focus or was hidden while the button was held, so
  the bridge kept the amp keyed. The bridge refused the command with "no such amplifier". Also in 1.0.0.
* Emulator: `AP`, and `ap old` for older firmware. `tools/tuner_test/` checks it.
* Live tuner switching is tested on a real amplifier. The *Hold to transmit* fix is tested in a browser with a simulated
  amplifier.

## 1.0.0
* First stable release.
* **Network TX is locked until the default password is changed.** While the password is still `admin`, the TX button,
  the REST and WebSocket API, MQTT and PTT follow cannot key an amplifier. **After an update this also applies to a bridge
  already in use that still has the default password.** Change it under *Settings → Login & TX* or with
  `login <user> <pass>` on the console. The PTT cable at the amplifier is not affected.
* The web page shows a red notice on every tab until then, with a button that opens the password setting. The console
  says it in `status`. `/api/info` has `defaultPassword`, and `allowNetTx` there now says if network TX is possible.
* Fixed: with network TX off, a raw CAT command written as `TX01;` or with a line break inside could still key the amp.
* Open web pages show a changed network TX setting at once, without a reload.
* Now tested on a real amplifier: the TX watchdog (*TX keep-alive* off), the amplifier firmware update over CAT and
  the LCD backlight.
* Fan speed: a stock XPA125B has no built-in fan, only a pin header for a 4-pin fan, so it reads 0.
* Not yet tested on hardware: Olimex ESP32-POE, ESP32-S3 with three amplifiers, Home Assistant discovery, and the
  FlexRadio, N1MM, CI-V and FT-817 radio links.
* README: the test status is now a table.

## 0.3.1
* Fixed: `RA;` always ended in a timeout. Its reply (12 raw ADC values, 62 characters) was longer than the
  48 characters the bridge accepted and was thrown away. The limit is now 96, the size of the amp's reply buffer.
* Emulator: `RA` values with 4 digits like the firmware. `tools/cat_test/` checks the `RA` reply.
* README: new screenshots of the current web page (amplifiers with radio links and TX keep-alive, tuner panel,
  the Settings page for an amplifier and a radio, CAT console, phone views). No firmware change.

## 0.3.0
* Supports the CAT commands of OpenXPA125B 1.0.0 (written for 1.0.0-rc2). Older amplifier firmware still works.
* Tuner panel on each amplifier card ([docs/tuner.md](docs/tuner.md)): signal path with the capacitors at the PA or the
  antenna output, L and C with their values, and the antenna impedance R ± jX the setting brings to 50 Ω. Store it for the
  band in use, or erase it. The coil values are estimates, the schematic gives none.
* `atuMatch` in the amp state and as set field (REST, WebSocket, MQTT `set/atuMatch`), from the CAT command `AM`.
* Tune result `no carrier` (`TU` state 5), and fault `control stalled` (`ST` bit 8), which counts as a protection trip.
* The tune result and the stored match are read right after a tune instead of up to 2 s later.
* Emulator: `AM`, tuning only with a carrier, fault bit 8. New host test `tools/tuner_test/`.

## 0.2.3
* TX watchdog for other applications: new switch per amplifier, *TX keep-alive* (`txKeepAlive`, default on =
  as before). Switched off, the bridge no longer repeats a `TX1` from the network: the application has to
  repeat it within the CAT TX timeout (`txTimeout`, 1…600 s), otherwise the amp goes back to receive by itself.
  PTT follow is not affected, the bridge keeps the amp keyed while the radio transmits.
* The switch is on the web page next to the timeout, in REST, WebSocket and MQTT (`set/txKeepAlive`), in Home
  Assistant and on the console (`txkeep <n> on|off`). It is stored on the bridge.
* `tools/cat_test/run.sh`: host test of the keying against the emulator; `bridge_test.py --tx` checks both modes.

## 0.2.2
* Settings page redesigned: a side menu (Network, Login & TX, MQTT, each amplifier and radio, with a short
  status such as the radio's name or "off"), fields in titled groups with hints, switches instead of
  checkboxes, and only the fields that apply (static IP only without DHCP, MQTT details only when enabled,
  radio fields by type and connection, PTT follow options only when a radio is chosen). A save bar at the
  bottom shows unsaved changes; Discard reverts them. On phones the menu scrolls sideways above the form.

## 0.2.1
* Radio links: a radio could flicker offline for a moment when data arrived in the same millisecond the
  online check ran (time difference wrapped around). With PTT follow that released the amp in the middle
  of a transmission (TCI: `radio offline`, `TX0`, `radio online`).
* TCI: the bridge pings the server every 10 s and reconnects when it gets no answer for 30 s or the
  WebSocket fails (before, a broken WebSocket stayed connected without data); valid 16 byte handshake key.
* CAT keying fix: urgent commands were queued in reverse order, so a `TX1` and a `TX0` sent shortly after
  each other could reach the amp as `TX0`, `TX1` and leave it keyed (until the amp's timeout). Urgent
  commands now keep their order, and a new `TX1`/`TX0` drops any older one that is still waiting.
* PTT follow logs why it keys and releases (`[follow] amp1 TX0, radio RX`), the amp's answer with its delay,
  protection trips while keyed by the radio, and every TX/RX change of a radio (`[rig1] TX at ... ms`).
* Web page: the radio line says `PTT follow off`, and a note shows while the radio transmits and the amp is
  not keyed.

## 0.2.0
* Radio links: the bridge reads frequency and TX state from radios and SDR programs, and each amplifier
  can follow one of them ([docs/radios.md](docs/radios.md)). Types: Hamlib `rigctld` (also wfview, SDR++,
  GQRX, SDRangel), TCI (WebSocket: ExpertSDR, Thetis, AetherSDR), FlexRadio SmartSDR API, N1MM RadioInfo
  UDP (N1MM+, DXLab, Log4OM), external (REST/MQTT/console), and Kenwood/Elecraft, Yaesu, Icom/Xiegu CI-V and
  Yaesu FT-817 CAT, each on a free UART or over TCP, optionally listen only.
* Band follow: `BN` when the radio changes band, only while neither the amp nor the radio transmits and after
  the frequency stayed in the band for 0.3 s.
* PTT follow (off by default, needs network TX allowed): `TX1`/`TX0` with the radio, never when the amp is on
  another band than the radio.
* Band mismatch: in the amp's state (`radio.bandMismatch`), on the web page and in Home Assistant.
* REST `/api/rigs`, WebSocket `rig` messages, MQTT `rigN/state` and `rigN/set`; amp state gets `radio`;
  Home Assistant *Radio frequency* and *Band mismatch*; console `status` lists the links, `rig <n> <freq>`.
* Settings: *Radio n* sections (fields shown by type) and *Follows radio*, *Follow the radio's band*,
  *Key with the radio* per amplifier. A UART that an enabled amp uses is never given to a radio.
* `tools/rig_sim.py` (simulated radio in every protocol) and `tools/rig_test/` (host test of all protocols,
  also over sockets against the simulator).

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
