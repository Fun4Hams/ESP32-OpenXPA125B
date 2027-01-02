# Testing

## Bridge test (`tools/bridge_test.py`)

Checks a running bridge over the network. It needs only Python 3, no extra packages.
Read-only by default:

```sh
python3 tools/bridge_test.py --host openxpa.local --user admin --password admin
python3 tools/bridge_test.py --host openxpa.local --mqtt <broker> [--mqtt-user U --mqtt-password P]
                                    # also read the bridge's MQTT topics and HA discovery for 5 s
```

It reads `/api/info` and `/api/amps`, sends `ID; FV; MT; ST; TR;` to every online amp, checks that
raw `TX1;` and invalid set requests are refused, loads the web page and listens to the WebSocket.

* `--write` toggles the ATU of every online amp and sets it back.
* `--tx` keys amp 1 with `TX1` for the amp's `TO` + 3 s (so the bridge has to rekey), releases it with
  `TX0` and prints a timeline of the bridge state and the amp's own `TX;` / `PT;` replies. Then it switches the TX
  keep-alive off, checks that a single `TX1` ends by the amp's timeout, and restores the setting. Use the IP
  address as `--host` if `.local` names resolve slowly on your computer. Needs a password other than the default, because network TX is locked until it is changed.
  **Only with the emulator, or with the radio off / into a dummy load.**

The script exits with 1 if anything failed.

## XPA125B emulator (`tools/xpa_emulator.py`)

Answers like an amplifier with the OpenXPA125B firmware (all commands and error codes of
`docs/cat-protocol.md`), so the bridge can be tested without an amplifier.

Wiring: a USB-UART adapter (3.3 V) on the Mac, connected to one amp port of the ESP32:
ESP TX → adapter RX, ESP RX → adapter TX, GND → GND.

```sh
pip install pyserial
python3 tools/xpa_emulator.py --port /dev/cu.usbserial-XXXX
```

`--pty` creates a virtual serial port instead (for other CAT software on the same computer), `--log`
prints every command. While it runs, type on its console:

| Command | Effect |
|---|---|
| `ptt on` / `ptt off` | rear PTT input: the radio transmits |
| `drive <W>` | drive power while keyed (> 10 W trips "over driving", 10 W or more aborts a tune, below 0.5 W counts as no carrier) |
| `swr <x>` | antenna SWR (> 3 makes a tune fail, and trips "high SWR" with the ATU off) |
| `band <0..10>` | band from the radio's band voltage (AUTO mode) |
| `temp <C>` | heatsink temperature (> 70 °C sets the warning) |
| `fault <hex>` | force fault flags (`fault 100` = control stalled), `fault 0` clears |
| `am old` / `am ok` | firmware before 0.3.3, `AM` and `AP` answer `?;` / normal |
| `ap old` / `ap ok` | firmware before 1.1.0, `AP` answers `?;` / normal |
| `fan stuck` / `fan ok` | fan tacho reads 0 although the PWM runs / normal |
| `boot [nak N] [checksum]` | start the bootloader's XMODEM-1K update mode (like PA + BAND + POWER, then PA) |
| `up ok` / `up e2` / `up e1` / `up old` | `UP`: arm with a token (default) / refuse with `E2` / reject the token with `E1` / old firmware (`?;`) |
| `off` / `on` | stop / resume answering (amp switched off or unplugged) |
| `state` | show the simulated state |

Fan: PWM 0 below 35 °C, rising to 100 % at 60 °C, at least 35 % while keyed; RPM = 3.6 × duty in 0.1 %.

**Amplifier firmware update:** the emulator answers `UP` like OpenXPA125B 0.3.2: `UP1` arms and returns a token, the
token sent back within 5 s (no other command in between) returns `UP2;` and switches to the bootloader
(`E3` while keyed or tuning, `E1` for a wrong token); for the manual way type `boot` (or start with `--boot`). The emulator stops answering
CAT, "erases" for 3 s and then asks for the file with `C` once a second, like the bootloader. Start the update on the bridge's
*XPA firmware* tab with any test file (a multiple of 16 bytes, e.g. `head -c 65536 /dev/urandom > test.xgf`).
At EOT the emulator writes what it received to `--fw-out` (default `xpa_received.xgf`, padding removed) and prints
its SHA-256, so it can be compared with `shasum -a 256 test.xgf`. `boot nak 20` rejects every 20th block once
(the bridge must resend it), `boot checksum` asks with NAK for the 8 bit checksum variant.

The simulation is simple: output power is 11 × drive (max 125 W) with the PA in line, a tune takes 3 s
(and ends with "no carrier" if none starts within 2 s), the best tuner setting is always `1,018,007` and the SWR rises with the distance from it,
`TX1` falls back after the `TO` timeout, and trips clear when PTT is released, as in the firmware.

## TX keying (`tools/cat_test/run.sh`)

Runs the bridge's CAT driver (`src/cat/cat_port.cpp`, compiled for the computer) against the emulator, no hardware
needed (g++ or clang and python3, about 35 s): `TX1` held past the timeout, TX keep-alive off (release without a
repeat, keyed with the application's own repeats), `TX0`, and PTT follow with keep-alive off. It also checks that the
longest reply, `RA` with 62 characters, is accepted.

## MQTT reconnect (`tools/mqtt_test/run.sh`)

Runs the MQTT bridge (`src/mqtt_bridge.cpp`, `src/dns_lookup.cpp`, compiled for the computer) with a simulated network,
name lookup and broker, in simulated time: outages, lookups that fail or never answer, failed subscriptions. Needs g++
and a firmware build before (for ArduinoJson).

## Firmware update sender (`tools/flasher_test/run.sh`)

Runs the bridge's own XMODEM-1K sender (`src/xpa_flasher.cpp`, compiled for the computer with small mocks in
`tools/flasher_test/mock/`) against the emulator over a pseudo terminal, no hardware needed:

```sh
tools/flasher_test/run.sh        # needs g++ (or clang), python3 and ArduinoJson from .pio/libdeps
```

It checks the update via `UP1` and token, the manual update mode with rejected blocks and the checksum variant
(the received file must be identical), and that `E3`, `E2`, a rejected token (`E1`) and old firmware stop the update
before anything is erased. ArduinoJson is taken from `.pio/libdeps` after the first PlatformIO build, or from
`ARDUINOJSON=/path/to/ArduinoJson/src`.

## CAT driver (`tools/tuner_test/run.sh`)

Runs the bridge's CAT driver and JSON layer (`src/cat/cat_port.cpp`, `src/amp_json.cpp`), compiled for the computer,
against the emulator. It checks the tuner setting (`AM`: set, erase, band change, refusals), the live setting (`AP`), the tune results including
"no carrier", the "control stalled" fault, that network TX is refused while the password is the default, and that older firmware without `AM` or `AP` still works. Same requirements as above.

```sh
tools/tuner_test/run.sh
```

## Radio links (`tools/rig_test/run.sh`, `tools/rig_sim.py`)

`tools/rig_test/run.sh` builds the radio protocol code (`src/rig/rig_proto.cpp`) on the host and runs

1. a unit test of every type (rigctld, TCI with its WebSocket framing, Flex, N1MM, Kenwood, Yaesu, CI-V,
   FT-817): frequencies, TX, split, errors, listen only, CI-V echo and address learning, and
2. every type over real sockets against the simulated radio: the frequency goes to 7.074 MHz, TX on, TX
   off, 21.074 MHz, and each type must report all of it.

Needs g++ (or clang++) and python3, no PlatformIO. `tools/rig_test/rig_probe` (built by the script) runs one
type against any server and prints what it reports, e.g. against a real rigctld:
`rig_probe rigctld 192.168.1.20 4532 30`.

`tools/rig_sim.py` simulates one radio in every protocol at once, to test a running bridge without a radio:

```sh
python3 tools/rig_sim.py --all --n1mm <bridge-ip>:12060
```

serves rigctld on 4532, Flex on 4992, TCI on 40001, Kenwood on 4600, Yaesu on 4601, CI-V on 4602 and
FT-817 on 4603 (TCP), and sends N1MM RadioInfo to the bridge. Point a radio link at the computer's IP
and the port, then type `14.074`, `7.1`, `tx`, `rx` or `sweep` (all bands, with a short TX on each) and
watch the amp follow. With a USB serial adapter (3.3 V) on the radio UART, `--serial /dev/ttyUSB0
--serial-dialect civ --baud 19200` (needs `pip install pyserial`) tests a serial link.

## Suggested checks with real amplifiers

1. `status` on the serial console: every amp `online` with plausible voltage and temperature.
2. `bridge_test.py` without options: all PASS.
3. Web page: switch PA and ATU, change band in MANUAL, back to AUTO.
4. Into a dummy load with low drive: tune from the web page, then key with *Hold to transmit* and
   check that the amp drops back to RX as soon as the button is released, and also when the web
   page is closed while keyed (the bridge sends `TX0`).
5. MQTT / Home Assistant: enable in Settings, check the device appears and the switches work.
6. Fan and backlight (OpenXPA125B 0.2.8 or later): the fan PWM follows the heatsink temperature, the
   *LCD light* button switches the amp's backlight. The fan speed stays 0 on a stock amp, which has only a pin
   header for a 4-pin fan.
7. Radio link: follow a radio (or `rig_sim.py`) with band follow on, change bands on the radio, and check
   that the amp follows only while nothing is keyed and that the web page warns while the bands differ.
   Try PTT follow only into a dummy load, at low power.
8. Tuner panel (OpenXPA125B 0.3.3 or later), PA off, 1 to 5 W: store a setting, check *SWR out*, change the band and
   back, and check that the setting is still there. With OpenXPA125B 1.1.0 or later, switch *Live* on, change L and C, check
   that *SWR out* follows, and that *Discard* brings the stored setting back. Press *Tune* without a carrier: the result is "no carrier".
9. Amplifier firmware update: flash the current `.xgf` again on the *XPA firmware* tab and check that the amp
   starts and comes back online on the bridge.
