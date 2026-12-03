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
  `TX0` and prints a timeline of the bridge state and the amp's own `TX;` / `PT;` replies. Use the IP
  address as `--host` if `.local` names resolve slowly on your computer. **Only with the emulator, or with the radio off / into a dummy load.**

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
| `drive <W>` | drive power while keyed (> 10 W trips "over driving", aborts a tune) |
| `swr <x>` | antenna SWR (> 3 makes a tune fail, and trips "high SWR" with the ATU off) |
| `band <0..10>` | band from the radio's band voltage (AUTO mode) |
| `temp <C>` | heatsink temperature (> 70 °C sets the warning) |
| `fault <hex>` | force fault flags, `fault 0` clears |
| `off` / `on` | stop / resume answering (amp switched off or unplugged) |
| `state` | show the simulated state |

The simulation is simple: output power is 11 × drive (max 125 W) with the PA in line, a tune takes 3 s,
`TX1` falls back after the `TO` timeout, and trips clear when PTT is released, as in the firmware.

## Suggested checks with real amplifiers

1. `status` on the serial console: every amp `online` with plausible voltage and temperature.
2. `bridge_test.py` without options: all PASS.
3. Web page: switch PA and ATU, change band in MANUAL, back to AUTO.
4. Into a dummy load with low drive: tune from the web page, then key with *Hold to transmit* and
   check that the amp drops back to RX as soon as the button is released, and also when the web
   page is closed while keyed (the bridge sends `TX0`).
5. MQTT / Home Assistant: enable in Settings, check the device appears and the switches work.
