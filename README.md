# ESP32-OpenXPA125B

Network bridge for the OpenXPA125B CAT protocol (Xiegu XPA125B amplifier).
One ESP32 talks to up to 2 amplifiers (3 on ESP32-S3) over their CAT jacks (115200 8N1),
makes them available over IP, and lets them follow the band (and optionally the PTT) of the radios and
SDRs that drive them: Hamlib rigctld, TCI, FlexRadio, N1MM UDP, and Kenwood/Elecraft, Yaesu, Icom/Xiegu CI-V
and FT-817 CAT over a serial port or TCP ([docs/radios.md](docs/radios.md)).

> [!CAUTION]
> ## Change the default password first: until then the bridge does not transmit
>
> A new bridge has the login `admin` / `admin`. **As long as the password is still `admin`, transmitting over the
> network is locked:** the *Hold to transmit* button, the REST and WebSocket API, MQTT and PTT follow from a radio
> cannot key an amplifier. Everything else works, and so does the PTT cable at the amplifier.
>
> **To unlock it,** open the web page → **Settings → Login & TX**, enter a new password and save, or type
> `login <user> <password>` on the serial console.
>
> **Updating from 0.3.1 or older:** a bridge that still uses the default password stops keying after the update,
> **including PTT follow**, until you change the password. A bridge with its own password works as before.

**Status: 1.1.1.** Written for OpenXPA125B 1.1.0; older versions work too,
without the functions they do not have. What changed: [CHANGELOG.md](CHANGELOG.md).

| Function | Tested with |
|---|---|
| CAT on two amplifiers, web page, REST, WebSocket, MQTT set/get | real amplifiers, ESP32 DevKit |
| MQTT reconnect after a WiFi outage with the setup access point open | real bridge, ESP32 DevKit |
| Network TX: `TX1` held past the amp's timeout, `TX0` releases | real amplifier, dummy load |
| TX watchdog (*TX keep-alive* off) | real amplifier |
| Amplifier firmware update over CAT (`UP`, XMODEM-1K) | real amplifier |
| LCD backlight (`BL`) | real amplifier |
| Network TX lock while the default password is set | keying with 1.0.0 on a real bridge; the lock itself in the host test and a browser test with mocked data |
| Tuner panel (`AM`) | real amplifier with 1.0.0-rc2 |
| Live tuner switching (`AP`, needs OpenXPA125B 1.1.0) | real amplifier |
| Radio links: TCI and Kenwood CAT over TCP, Yaesu CAT over TCP, Hamlib rigctld (band and PTT follow) | Hermes Lite 2 with Thetis, Yaesu FTX-1 |
| Radio links: FlexRadio, N1MM UDP, Icom/Xiegu CI-V, Yaesu FT-817 | **not on hardware**, only the radio simulator (`tools/rig_sim.py`) and the host test |
| Fan speed (`FR`) | **not with a fan.** A stock XPA125B has no built-in fan, only a pin header where a 4-pin fan can be added, so the speed reads 0 |
| Olimex ESP32-POE, including Ethernet | **not on hardware**, it builds |
| ESP32-S3 with three amplifiers | **not on hardware**, it builds |
| Home Assistant discovery | **not tested** |

Use network keying only with a setup you can watch: the bridge keeps the amplifier keyed until it gets `TX0`, the web page that keyed it disconnects, or the amp goes offline.

## Radios and SDRs

Each amplifier can follow one *radio link*: a radio or SDR program the bridge reads frequency and TX
state from. When the radio changes band, the bridge sets the amp's band (`BN`), only while nothing is
keyed; optionally it keys the amp with the radio (PTT follow, off by default; the PTT cable stays the
safer way), and it warns when radio and amp are on different bands.

| Type | Covers |
|---|---|
| Hamlib `rigctld` (TCP) | about 300 radios through rigctld, Icom LAN radios through wfview, SDR++, GQRX, SDRangel |
| TCI (WebSocket) | ExpertSDR (SunSDR), Thetis (ANAN, Hermes Lite 2), AetherSDR |
| FlexRadio (TCP 4992) | Flex 6000/8000, straight from the radio |
| N1MM RadioInfo (UDP) | N1MM+, DXLab Commander, Log4OM, DXLog |
| Kenwood / Elecraft CAT | TS-480/590/890/990/2000, K3, KX2/KX3, K4, TX-500, Thetis/SDR Console TS-2000 CAT |
| Yaesu CAT | FT-991/A, FT-710, FT-891, FTDX10/101/3000/1200 |
| Icom / Xiegu CI-V | IC-7300, IC-705, IC-7610, IC-9700, IC-7100 …, Xiegu G90, G106, X5105, X6100, X6200 |
| Yaesu FT-817 binary | FT-817/818, FT-857, FT-897 |
| External | REST, MQTT or the console (Node-RED, Home Assistant, scripts) |

The serial types run on a free UART of the ESP32 (1 amp + 1 radio on the DevKit and the POE board,
2 amps + 1 radio on the S3) or on TCP (ser2net and similar), and can listen only when PC software is
the CAT master. Setup, wiring and the safety notes: [docs/radios.md](docs/radios.md).

## Web frontend

Open `http://openxpa.local/` (or the IP) and log in. Tabs:

* **Amplifiers:** one card per amp that is enabled in the settings, with live meters, fan PWM and speed, faults and controls for each amp (PA, ATU, AUTO/MANUAL,
  band, tune, tuner setting ([docs/tuner.md](docs/tuner.md)), CAT TX timeout, TX keep-alive, LCD backlight, power off), the radio it follows with a band mismatch warning, and a *Hold to transmit* button when network TX is allowed.
  Below the amps, one card per radio link (frequency, band, TX, connection state). The page sends
  `TX1` when the button is pressed (the bridge keeps the amp keyed) and `TX0` when it is released or
  the page loses focus; if the page disconnects, the bridge sends `TX0` itself.
* **CAT console:** raw CAT commands to any amp.
* **XPA firmware:** update an amplifier's firmware with an `.xgf` file. The file is uploaded to the bridge,
  which then sends it to the amp's bootloader with XMODEM-1K over the CAT port (see below).
* **Settings:** network, login, network TX on/off, MQTT and Home Assistant discovery, pins of every port,
  radio links and which radio each amp follows.
* **System:** status, update of the bridge's own firmware (upload `firmware.bin`), reboot.

![Amplifiers tab: amp 1 keyed by its radio on 20 m, amp 2 idle on 40 m, radio links below](docs/images/web-amplifiers.png)

*Amplifiers tab with two amps and two radio links. Amp 1 follows an IC-7300 (CI-V) with band and PTT follow and is
keyed by the radio on 20 m: 96 W out from 8.6 W drive, SWR 1.18, 17.9 A at 13.4 V, fan at 42 %, tuner match stored
for 20 m. Amp 2 follows a Hermes Lite 2 over TCI (band only) and is idle on 40 m. Below the amps, one card per radio
link. All screenshots are rendered from `web/index.html` with mocked data, not from a real amplifier.*

The *Tuner* line on each card opens the tuner panel ([docs/tuner.md](docs/tuner.md)):

<img src="docs/images/web-tuner.png" alt="Tuner panel" width="420">

![Settings: Amplifier 1 with CAT port and radio follow](docs/images/web-settings-amp.png)

*Settings: side menu with the bridge, each amplifier and each radio, and a save bar for unsaved changes. Here
amplifier 1: CAT port and which radio it follows.*

![Settings: Radio 1, an IC-7300 on CI-V](docs/images/web-settings-radio.png)

*Settings for a radio link: only the fields for its type and connection are shown (here CI-V on a UART).*

![CAT console tab](docs/images/web-cat-console.png)

*CAT console: raw commands to one amp (here `ID`, `FV`, `MT`, `ST`, `TR`, `AM`).*

<img src="docs/images/web-phone.png" alt="Amplifiers tab on a phone" width="260"> <img src="docs/images/web-phone-settings.png" alt="Settings on a phone" width="260">

*On a phone (390 px wide): tabs and the settings menu scroll sideways, meters and buttons wrap.*

The page is `web/index.html`. `scripts/embed_web.py` gzips it into `include/web_index.h` at every
build, so it is part of the firmware and of every update; no file system upload is needed.

**Partitions:** `esp32dev` and `esp32-poe` use `min_spiffs.csv` (2 × 1.9 MB app for OTA, LittleFS for
the configuration). Coming from an older build, flash once over USB; this erases the stored
configuration.

## Behind a reverse proxy

The web page uses only relative URLs (`api/...`, `ws`), so it works at the root of the bridge and also
when a reverse proxy publishes it under a sub-path such as `https://example.org/xpa/`. The proxy has
to strip the prefix, pass WebSocket upgrades through and not buffer firmware uploads. If the page is
opened without the trailing slash (`/xpa`), it reloads itself as `/xpa/`; the nginx example below
redirects that on the proxy already.

```nginx
# inside the server { } block of https://example.org
location = /xpa {
    return 301 /xpa/;
}

location /xpa/ {
    # the trailing slash strips /xpa/: /xpa/api/info -> http://openxpa.local/api/info
    proxy_pass http://openxpa.local/;
    proxy_http_version 1.1;

    # WebSocket (/xpa/ws)
    proxy_set_header Upgrade $http_upgrade;
    proxy_set_header Connection $connection_upgrade;
    proxy_read_timeout 1h;
    proxy_send_timeout 1h;

    # basic auth of the bridge: nginx passes the Authorization header on unless you
    # add your own auth_basic here (then log in to the bridge with the same user/password
    # or turn the bridge's login off). Never set Authorization to "" here.
    proxy_set_header Host $host;
    proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    proxy_set_header X-Forwarded-Proto $scheme;

    # firmware.bin (bridge) and .xgf (amp) uploads
    client_max_body_size 8m;
    proxy_request_buffering off;
    proxy_buffering off;
}
```

and once in the `http { }` block:

```nginx
map $http_upgrade $connection_upgrade {
    default upgrade;
    ''      close;
}
```

Use the bridge's IP address in `proxy_pass` if the proxy cannot resolve `openxpa.local` (mDNS).
REST clients then use `https://example.org/xpa/api/...`; the WebSocket is `wss://example.org/xpa/ws`.
MQTT does not go through the proxy.

## Amplifier firmware update (XMODEM-1K)

The XPA125B's vendor bootloader takes update files (`.xgf`, stock or OpenXPA125B) on the CAT jack with
XMODEM-1K at 115200 8N1, so the bridge can update every amp it is connected to:

1. **XPA firmware** tab: choose the amp and the `.xgf` file, *Upload and start*. The bridge keeps the file in its
   spare OTA partition (up to 496 KiB) and stops CAT on that port.
2. With *Enter update mode over CAT* ticked (OpenXPA125B 0.3.2 or later) the bridge sends `UP1`, the amp arms
   and answers with a random token (`UP4821;`), and the bridge sends the token straight back (`UP4821;`, within 5 s,
   nothing in between). The amp answers `UP2;` and jumps into the bootloader's update mode. If it refuses (`E3` keyed
   or tuning, `E2` unknown bootloader, `E1` wrong token, `?` older firmware), nothing is erased and the page says why. Unticked, enter update mode at the amp: switch off, hold **PA** and
   **BAND**, press **POWER**, then **PA** (UPDATE); the bridge waits up to 5 minutes.
3. The bootloader erases the firmware and asks for the file with `C`; the bridge sends it in 1024 byte blocks with
   CRC-16 (8 bit checksum if the receiver asks with NAK) and ends with EOT. The amp then starts the new firmware
   and CAT on the port starts again by itself.

**Entering update mode erases the amplifier's firmware**, whichever way: it only works again after a successful
upload. The web page asks before it starts. If the upload fails, enter update mode again **by hand** (PA + BAND
while switching on, then PA) and send the file again with *Start with stored file*. If the amp is switched off
without firmware, the bootloader can hang with the power latched on: unplug the DC supply first. The bootloader
itself is never changed.
The bridge refuses a plain `firmware.bin` (it must be the encrypted `.xgf`). The stored file is dropped when
the bridge's own firmware is updated, since that uses the same partition. REST: `/api/flash` (see the API docs).

## Build (VS Code + PlatformIO)

Open this folder in VS Code with the PlatformIO IDE extension. **Upload** and **Monitor** use the default
environment `esp32dev`; pick another one in the status bar (or `pio run -e esp32-poe -t upload`). Never
upload all environments to one board. `pio run -e esp32dev -e esp32-poe -e esp32s3` builds all three.

| Env | Board | Network | Amps | CAT pins (RX / TX) |
|---|---|---|---|---|
| `esp32dev` | ESP32 DevKit | WiFi | 2 | amp1 GPIO18 / GPIO19, amp2 GPIO16 / GPIO17 |
| `esp32-poe` | Olimex ESP32-POE | Ethernet (LAN8720), WiFi fallback | 2 | amp1 GPIO36 / GPIO4 (UEXT 4 / 3), amp2 GPIO35 / GPIO33 (EXT2) |
| `esp32s3` | ESP32-S3 DevKitC-1 | WiFi | 3 | amp1 GPIO4 / GPIO5, amp2 GPIO6 / GPIO7, amp3 GPIO15 / GPIO16 |

Pins and UARTs are only defaults: they are stored in the configuration and can be changed later.
The CAT jack is 3.3 V TTL: connect ESP TX to the amp's RX (PB11), ESP RX to the amp's TX (PB10), and GND.
Put a 1 kΩ resistor in series with each ESP RX line: when the amp is on and the ESP32 is not, the amp's TX
line can otherwise feed the ESP32 through its pin and stop it from booting. On a DevKit this showed up with
GPIO26 (an RTC pin), which is why amp 1 moved to GPIO18/19.

## Wiring the 3.5 mm CAT jack

Each amplifier needs three wires from its rear "CI-V" jack (a 3.5 mm stereo / TRS socket) to one UART of the
ESP32. Both sides use 3.3 V logic, so no level shifter is needed; only the 1 kΩ series resistor in the ESP RX line.

| Plug contact | Amplifier signal (STM32) | ESP32 side |
|---|---|---|
| Tip | amp TX, data out (PB10, USART3 TX) | → 1 kΩ → ESP **RX** pin |
| Ring | amp RX, data in (PB11, USART3 RX) | ← ESP **TX** pin |
| Sleeve | GND | GND |

The amp's TX idles high (about 3.3 V between tip and sleeve with the amp on), which is a quick check of a
self-made cable. A swapped TX/RX does no harm with 3.3 V on both sides and the 1 kΩ resistor: the amp simply
does not answer (`offline` on the web page).

Do not connect the radio's own CI-V or CAT line to this jack at the same time; the bridge is the only CAT
master. To let the amp follow the radio, connect the radio to the bridge instead (a radio link, see
[docs/radios.md](docs/radios.md)). PTT, band voltage and ALC stay on the ACC socket as before.

**ESP32 DevKit** (`esp32dev`), two amps:

![Wiring: ESP32 DevKit to two XPA125B](docs/images/wiring-esp32dev.svg)

**Olimex ESP32-POE** (`esp32-poe`), two amps, Ethernet. Amp 1 on the UEXT connector (pin 2 GND, pin 3 TX,
pin 4 RX), amp 2 on EXT2:

![Wiring: Olimex ESP32-POE to two XPA125B](docs/images/wiring-esp32-poe.svg)

**ESP32-S3 DevKitC-1** (`esp32s3`), three amps:

![Wiring: ESP32-S3 to three XPA125B](docs/images/wiring-esp32s3.svg)

All grounds are common: every amp's sleeve goes to an ESP32 GND pin. With the amps on one supply and the ESP32
powered from a USB port of a computer that is grounded elsewhere, keep the CAT cables short and avoid ground loops
through the shack.

The pins are saved in the configuration once it has been written, so a board that already has a
configuration keeps its old pins after a firmware update. Change them on the console with
`port <n> <uart> <rx> <tx>` (e.g. `port 1 1 18 19`) or with `factory-reset`.
On the ESP32-S3 the console runs on the native USB port, so UART0 is free for the third amp.

## First setup

1. Flash, open the serial monitor (115200) and type `help`.
2. Either set WiFi on the console (`wifi <ssid> <pass>`, then `reboot`), plug in Ethernet on the
   ESP32-POE, or join the setup access point `OpenXPA-xxxx` (password `openxpa125b`), which opens
   after 20 s without a network (60 s when WiFi is configured, 2 min after a lost connection).
3. **Change the login:** `login <user> <pass>` (default `admin` / `admin`), or on the web page under *Settings → Login & TX*.
   Network TX stays locked until the password is changed.
4. `status` shows the network and every amplifier; `amp1 MT;` sends a raw CAT command.

## How the CAT driver works

* One command at a time per port, then wait for its reply (150 ms timeout). User commands go
  before polling. After 3 missed replies an amp counts as offline and is probed with `ID;` every 2 s.
* Polling: `MT ST PT PE` every 250 ms (per amp, configurable), `FP FR` every second,
  `PS OP AT BM BN TO BL TX TU TR AM` every 2 s, `TU` fast while a tune runs. `FP`, `FR`, `BL` and `AM` are no longer
  polled once the amp answers them with `?;` (OpenXPA125B older than 0.2.8, `AM`: 0.3.3, `AP`: 1.1.0), until it comes back online. Every reply updates a cached state, and changes are reported to
  listeners (web API and MQTT).
* **Network keying:** `TX1` keys, `TX0` releases. While keyed the bridge repeats `TX1` 2 s before
  the amplifier's timeout (`TO`) runs out, until `TX0`. A web page that disconnects while keyed gets
  a `TX0` sent for it.
  Network TX is locked while the login has the default password, and can be switched off completely (`allowNetTx`).
* **TX watchdog for other applications:** switch *TX keep-alive* off (per amp, `txKeepAlive`) and the bridge no
  longer repeats `TX1`. The application has to repeat it within the CAT TX timeout, otherwise the amp drops back to
  receive. See *TX watchdog* in [docs/api.md](docs/api.md).

## Layout

| Path | Contents |
|---|---|
| `platformio.ini` | build environments |
| `include/` | all header files; `include/config.h` holds compile-time defaults (timeouts, poll rates, pins) |
| `src/settings.cpp` | configuration, JSON in LittleFS `/config.json` |
| `src/net_manager.cpp` | Ethernet, WiFi, setup AP, mDNS |
| `src/cat/cat_port.cpp`, `include/cat/` | CAT driver and cached amp state |
| `src/amps.cpp` | all ports, change listeners |
| `src/rigs.cpp`, `include/rigs.h` | radio links (TCP, WebSocket, UDP, UART in their own task) and the band/PTT follow logic |
| `src/rig/rig_proto.cpp`, `include/rig/` | radio CAT protocols: rigctld, TCI, Flex, N1MM, Kenwood, Yaesu, CI-V, FT-817 (plain C++, host tested) |
| `src/console.cpp` | serial console |
| `src/amp_json.cpp` | JSON state and set commands shared by all interfaces |
| `src/web_api.cpp` | HTTP server: REST under `/api`, WebSocket `/ws` |
| `src/mqtt_bridge.cpp` | MQTT and Home Assistant discovery |
| `src/dns_lookup.cpp` | Name lookup for the MQTT broker and radio links |
| `src/xpa_flasher.cpp` | amplifier firmware update: XMODEM-1K sender on a CAT port |
| `include/app_lock.h` | lock between the web server task and `loop()` |
| `docs/api.md` | REST, WebSocket and MQTT reference |
| `web/index.html` | web frontend (single file) |
| `scripts/embed_web.py` | build step: web page into the firmware |
| `tools/xpa_emulator.py` | XPA125B emulator on a serial port, for tests without an amplifier |
| `tools/bridge_test.py` | network test of a running bridge |
| `tools/flasher_test/` | host test of the XMODEM-1K firmware update sender against the emulator |
| `tools/tuner_test/` | host test of the CAT driver and JSON layer against the emulator |
| `tools/rig_sim.py` | simulated radio in every supported protocol (TCP, UDP, serial) |
| `tools/rig_test/` | host test of the radio protocols, also over sockets against `rig_sim.py` |
| `docs/radios.md` | radios and SDRs: types, setup, wiring, band and PTT follow |
| `docs/tuner.md` | tuner setting by hand, coil values and how they were estimated |
| `docs/testing.md` | how to test |
| `docs/images/` | web page screenshots and wiring diagrams (SVG) |
| `docs/cat-protocol.md` | CAT protocol of the amplifier firmware |

## Changes and license

See [CHANGELOG.md](CHANGELOG.md).

Copyright (C) 2026 the ESP32-OpenXPA125B authors. This program is free software: you can redistribute
it and/or modify it under the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version. It is distributed
WITHOUT ANY WARRANTY; see [LICENSE](LICENSE).
