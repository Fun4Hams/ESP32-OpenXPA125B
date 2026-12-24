# Radios and SDRs

The bridge can read the frequency and the TX state of the radio that drives each amplifier, and let the
amplifier follow it:

* **Band follow:** when the radio moves to another band, the bridge sets the amp's band with `BN`. This
  works with any radio, including radios that give the XPA125B no band voltage.
* **PTT follow (optional, off by default):** when the radio transmits, the bridge keys the amp with `TX1`,
  and it sends `TX0` when the radio is back on receive.
* **Band mismatch warning:** the web page, the amp's state (REST, WebSocket, MQTT) and Home Assistant
  show when the radio is on a different band than the amp.

A **radio link** is one radio or SDR program. There are as many links as amplifier ports (2, or 3 on the
ESP32-S3). Each amplifier can follow one link, and several amps can follow the same one. Configure
everything on the web page under **Settings**: set *Radio n* first, then pick it under *Follows radio* in
the amplifier's section.

**Status:** tested with a real setup: Hermes Lite 2 with Thetis over TCI and over Thetis' Kenwood CAT on TCP (type `kenwood`), band follow and PTT follow (0.2.1); Yaesu FTX-1 as type `yaesu` over TCP (network serial port) and through Hamlib `rigctld`, band follow and PTT follow (0.2.1). All other types are tested
against the simulator in `tools/rig_sim.py` only (see [testing.md](testing.md)). Check each setup on a dummy load
before you rely on it.

## Supported radios and programs

| Type | Connection | Radios and programs | Frequency | TX state |
|---|---|---|---|---|
| `rigctld` | TCP, port 4532 | Every radio that [Hamlib](https://hamlib.github.io/) supports (about 300), through `rigctld` on a PC or Raspberry Pi; **wfview** (Icom LAN/WiFi radios: IC-705, IC-7610, IC-9700, IC-R8600 ...); **SDR++** (Rigctl server module); **GQRX** (remote control, port 7356); **SDRangel** (rigctl server) | polled `f` | polled `t` (GQRX and some SDR programs: none) |
| `tci` | WebSocket, port 40001 | ExpertSDR2/3 (SunSDR), Thetis (ANAN, Hermes Lite 2), AetherSDR (port 50001), other programs with a TCI server | `vfo`, TX VFO when split is on | `trx` and `tune` |
| `flex` | TCP, port 4992 | FlexRadio 6000 and 8000 series (SmartSDR API, directly from the radio) | TX slice (`tx=1`) or a fixed slice | interlock state (`PTT_REQUESTED`, `TRANSMITTING`) |
| `n1mm` | UDP, port 12060 | N1MM+ (*Broadcast Data → Radio*), DXLab Commander, Log4OM, DXLog: anything that sends N1MM *RadioInfo* | `TXFreq`, else `Freq` | `IsTransmitting` (no PTT follow) |
| `external` | REST / MQTT / console | Node-RED, Home Assistant, scripts | as sent | as sent (no PTT follow) |
| `kenwood` | UART or TCP | Kenwood TS-480, TS-590, TS-890, TS-990, TS-2000; Elecraft K3/K3S, KX2, KX3, K4; Lab599 TX-500; SDR programs with Kenwood TS-2000 CAT (Thetis, SDR Console) over a serial or TCP port | `IF;` (`FB;` when TX is on VFO B) | from `IF;`, and `TX`/`RX` reports with AI on |
| `yaesu` | UART or TCP | Yaesu FTX-1, FT-991/A, FT-710, FT-891, FTDX10, FTDX101, FTDX3000, FTDX1200 | `FA;`/`FB;` (TX VFO from `FT;`) | `TX;` |
| `civ` | UART or TCP | Icom IC-7300, IC-705, IC-7610, IC-9700, IC-7100, IC-7851, IC-7000 and others; Xiegu G90, G106, X5105, X6100, X6200 | `03`, and transceive broadcasts | `1C 00` |
| `ft817` | UART or TCP | Yaesu FT-817/818, FT-857, FT-897 (5 byte binary CAT, 8N2) | `03` | `F7` (bit 7 clear while transmitting, as Hamlib reads it) |

`TCP` for the serial types means CAT on a network serial port (ser2net, ESP-Link, a radio's own TCP CAT
server such as Thetis). The bridge only asks for frequency and TX state: it never changes anything on
the radio.

> **Never set a Kenwood or Elecraft radio to type `yaesu`.** The Yaesu type polls `TX;`, which is a
> harmless read on a Yaesu but **keys the transmitter** on Kenwood and Elecraft radios. The `kenwood`
> type never sends `TX;`.

USB-only connections (IC-7300 and IC-705 USB, FT-991A USB) do not reach the ESP32 directly. Use the
radio's serial jack (IC-7300 *REMOTE* CI-V jack, FT-991A RS-232 port), or run `rigctld` or wfview on a
computer that has the USB cable, and connect the bridge to it over the network.

### Settings of a radio link

| Field | Used by | Meaning |
|---|---|---|
| Name | all | shown on the web page |
| Type | all | see the table above; `none` switches the link off |
| Connection | kenwood, yaesu, civ, ft817 | `Serial (UART)` on the ESP32, or `Network` (TCP) |
| Host | network types | IP address or host name of the radio or program (`.local` names work over mDNS) |
| Port | network types | 0 = the default of the type (4532, 40001, 4992, 12060); required for TCP serial servers |
| UART, RX pin, TX pin | serial | a UART that no amplifier uses (see below) |
| Baud | serial | 0 = default (Kenwood 9600, Yaesu 38400, CI-V 19200, FT-817 9600); set it to the radio's CAT rate |
| Inverted serial levels | serial | inverts RX and TX on the ESP32 (for an inverting interface) |
| CI-V address | civ | the radio's address in hex; `00` = learn it from the first frame on the bus (listen only) |
| Channel | tci, flex, n1mm | TCI receiver (0 = first); Flex slice (`-1` = the TX slice); N1MM radio number (0 = any) |
| Listen only | kenwood, yaesu, civ | the bridge sends nothing and reads what passes by (see below) |
| Poll interval | rigctld and serial types | how often frequency and TX state are asked for (default 250 ms) |

Fields that do not apply to the selected type are hidden. The *Radios* cards on the *Amplifiers* tab show
each link's state, frequency, band, TX and its last message (connect errors, unsupported commands).

### Setting up the programs

* **Hamlib rigctld:** `rigctld -m <model> -r /dev/ttyUSB0 -s <baud> -T 0.0.0.0` (find the model number with
  `rigctl -l`). rigctld serves several clients at once, so WSJT-X or a logbook can use it at the same time.
* **wfview:** *Settings → External control → Enable RigCtld*, note the port (default 4533).
* **SDR++:** add the *Rigctl Server* module, set the port, enable *Listen*.
* **GQRX:** *Tools → Remote control* (port 7356). GQRX does not report TX.
* **TCI (ExpertSDR, Thetis):** enable the TCI server in the program's settings and note its port.
* **FlexRadio:** the radio's IP address, port 4992. Channel `-1` follows the slice that has the TX flag.
* **N1MM+:** *Config → Configure Ports … → Broadcast Data*: tick *Radio* and add `<bridge-ip>:12060`. The
  bridge listens on all addresses, so a broadcast address (`192.168.1.255:12060`) works too, and several
  bridges can listen to one N1MM.

## Serial radios: which UART

A serial radio needs a UART of its own; network radios need no hardware at all.

| Board | UARTs for amps and radios | Typical use |
|---|---|---|
| ESP32 DevKit (`esp32dev`) | UART1, UART2 (UART0 is the console) | 2 amps, or 1 amp + 1 serial radio |
| Olimex ESP32-POE (`esp32-poe`) | UART1, UART2 | 2 amps, or 1 amp + 1 serial radio |
| ESP32-S3 DevKitC-1 (`esp32s3`) | UART0, UART1, UART2 (console on USB) | 3 amps, or 2 amps + 1 serial radio |

To put a radio on a UART, disable the amplifier that uses it (or move that amp to another UART) and give
the radio that UART and two free pins. A UART that an enabled amp uses is never given to a radio: the
radio's card then says `UART2 is used by amplifier 2`. Any GPIO that can be an output works as TX, as for
the amps (not the flash pins).

## Wiring a serial radio

The ESP32 has 3.3 V logic and its pins are **not 5 V tolerant**.

| Radio CAT port | Interface |
|---|---|
| RS-232 (DB9: Kenwood, Elecraft K3, Yaesu FT-991A/FTDX10, many others) | a MAX3232 module (3.3 V) between the ESP32 and the radio, null modem or straight depending on the radio |
| 3.3 V TTL (some Xiegu ports, Elecraft KX accessory cables) | direct, with a 1 kΩ resistor in series with ESP RX |
| 5 V TTL (Yaesu FTX-1 *TUNER/LINEAR* jack = CAT-3, 38400 baud by default; FT-817/857/897 ACC jack; older Kenwood TTL ports) | a level shifter (BSS138 module) for RX; TX directly is fine for most 5 V inputs |
| Icom/Xiegu CI-V (3.5 mm jack, one wire for both directions, open collector, idle high) | ESP TX through an open drain buffer (74LVC1G07 at 3.3 V; its output may be pulled up to 5 V) onto the CI-V line, and the CI-V line to ESP RX through a 10 kΩ resistor with a Schottky diode (BAT54) from RX to 3.3 V; common ground. The bridge ignores the echo of its own frames. |

**Listen only** (Kenwood, Yaesu, CI-V): when a PC program is already the CAT master, connect only ESP
**RX** (through the interface) and GND to the radio's data **out** line (on CI-V: the bus) and tick *Listen
only*. The bridge then sends nothing and reads the radio's answers to the PC (and, on CI-V, the
transceive broadcasts and the commands the PC sends, such as WSJT-X keying with `1C 00 01`). Without
anything polling, a Kenwood or Yaesu radio only reports changes with *Auto Information* on, and an Icom
only with *CI-V Transceive* on. A listen only link counts as offline after 15 minutes without data.

## Following a radio

Set per amplifier in **Settings → Amplifier n**:

* **Follows radio:** `none` or the radio link.
* **Follow the radio's band** (default on): the bridge sends `BN` when the radio's transmit frequency is in
  another amateur band than the amp's band. It waits until the frequency has stayed in the new band for
  0.3 s, and it never sends while the amp is keyed or the radio transmits (the amp would refuse with `E3`
  anyway). `BN` switches the amp to MANUAL, as the BAND key does, and the amp stores the band in its
  EEPROM like a key press: this only happens on a band change, not while tuning within a band. A failed `BN` is
  repeated every second, after 3 failures every 10 s.
* **Key with the radio (PTT follow)** (default off): `TX1` when the radio transmits, `TX0` when it stops,
  the link goes offline or the settings change. Needs *Allow keying (TX) over the network*, a login password
  other than the default `admin` (until then network TX is locked), a type that is
  polled or keeps a connection (`rigctld`, `tci`, `flex`, `kenwood`, `yaesu`, `civ`, `ft817`), and the amp
  on the radio's band: **the bridge never keys an amp that is on another band than the radio** or whose
  band is unknown.

Bands the amp knows: 160, 80, 60 (5.06–5.45 MHz), 40, 30, 20, 17, 15, 12, 10 and 6 m. A frequency outside
these (general coverage receive, 2 m) changes nothing and shows as `out of band`.

### PTT follow is not a PTT cable

CAT reports TX state only after the radio has started to transmit, and polling adds up to one poll
interval (250 ms by default) plus the network. The amp's relays then switch while RF is already present
(hot switching), which wears the relays and can damage the amplifier. **Use the PTT cable (ACC socket)
for keying whenever possible**, and use PTT follow only:

* with a radio that delays its RF after keying (FlexRadio *TX delay* / interlock timing, ExpertSDR and
  Thetis TX delay, sequencer settings), set to more than the worst-case delay of the link, and
* where no PTT line can be run, at low power first, on a dummy load.

Band follow does not have this problem: it only changes bands while nothing is keyed.

## Interfaces

* **Amp state** (REST, WebSocket, MQTT): `radio` with the followed link's frequency, band, TX, follow
  settings, `bandMismatch`, `keyedByRadio` and the last `action`. See [api.md](api.md).
* **Radio links:** `GET /api/rigs`, `GET /api/rigs/<n>`; WebSocket `{"type":"rig",...}`; MQTT
  `base/rigN/state` (retained).
* **External input:** `POST /api/rigs/<n>` with `{"freq": 14074000, "tx": false}`, MQTT `base/rigN/set`
  (`14.074`, `14074`, `14074000` or JSON), console `rig <n> <freq> [tx|rx]`.
* **Home Assistant:** *Radio frequency* sensor and *Band mismatch* binary sensor per amp.
* **Console:** `status` lists each link and what each amp follows.
