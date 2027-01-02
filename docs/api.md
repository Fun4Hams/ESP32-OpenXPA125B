# ESP32-OpenXPA125B network API

All HTTP and WebSocket access needs the login (HTTP basic auth, default `admin` / `admin`,
change it with `login <user> <pass>` on the serial console or via `/api/config`).
**Network TX is locked until the default password is changed**, see [Network TX](#network-tx-keying).
Amplifiers are numbered from 1. Values are in physical units; `null` means not known yet
(amp offline or not polled yet).

## Amplifier state

```json
{
  "amp": 1, "name": "XPA125B #1", "enabled": true, "online": true,
  "flashing": false,
  "id": "OpenXPA125B", "fw": "1.1.0",
  "power": true, "pa": true, "paInLine": false, "atu": true,
  "bandMode": "AUTO", "band": "20m", "bandIndex": 5,
  "ptt": false, "catTx": false, "txHold": false, "txTimeout": 10, "txKeepAlive": true, "backlight": true,
  "flags": 0, "faults": [], "trip": false, "warning": false,
  "tune": {"state": "ok", "metric": 412, "word": "108E48"},
  "atuMatch": {"band": "20m", "stored": true, "type": 1, "l": 18, "c": 7},
  "atuLive": {"band": "20m", "active": false, "type": null, "l": null, "c": null},
  "meters": {"powerIn": 4.2, "powerOut": 98.5, "swrIn": 1.05, "swrOut": 1.21,
             "temp": 38.5, "current": 15.2, "voltage": 13.62, "alc": 2730},
  "fan": {"duty": 35.0, "pwm": 1750, "rpm": 2100, "tacho": 70.0},
  "radio": {"rig": 1, "name": "IC-7300", "type": "civ", "online": true, "freq": 14074000,
            "band": "20m", "tx": false, "mode": null, "followBand": true, "followTx": false,
            "bandMismatch": false, "keyedByRadio": false, "action": "band 20m (14.074000 MHz)"},
  "stats": {"replies": 1234, "timeouts": 0, "lastSeenMs": 120}
}
```

`fan` comes from `FP` and `FR`: `duty` is the fan PWM in %, `pwm` the raw compare value (0…5000), `rpm` the
speed from the tacho (2 pulses per revolution) and `tacho` the tacho pulses per second. `rpm` 0 with a
`duty` above 0 means the fan is blocked or its tacho is not connected. `backlight` is the LCD backlight
(`BL`). Amps with OpenXPA125B older than 0.2.8 do not know these commands: the values stay `null`.
`flashing` is true while the port is used for a firmware update of this amp (it is then offline for CAT).

`radio` is the radio link the amp follows (see [radios.md](radios.md)); `{"rig": 0}` when it follows none.
`freq` is the radio's transmit frequency in Hz, `band` its amplifier band (`null` outside the amp's bands),
`bandMismatch` is true while radio and amp are online and on different bands, `keyedByRadio` while the bridge
keeps the amp keyed for the radio (PTT follow), and `action` the last thing the bridge did for it.

`trip` is set when one of the protection flags (bits 0, 1, 3, 4, 5, 6 and 8 of `ST`) is set,
`warning` for high power or over temperature. `tune.state` is `none`, `ok`, `running`, `failed`,
`aborted` or `no carrier` (`metric` is then `null`). `faults` names the flags; `control stalled` (bit 8) means that the
amp switched its PA off because its control loop or measurement stopped (OpenXPA125B 1.0.0).

`atuMatch` is the tuner setting stored for the band in use (`AM`): `type` 0 = capacitors at the PA output, 1 = at the
antenna output, `l` and `c` 0…255, one bit per relay (see [tuner.md](tuner.md)). With `stored` false the band has none and
the three values are `null`. `atuMatch` itself is `null` until it has been read, and for OpenXPA125B older than 0.3.3.

`atuLive` is the live tuner setting (`AP`): with `active` true the amp uses these values instead of `atuMatch`, without
having stored them. It is `null` until it has been read, and for OpenXPA125B older than 1.1.0.

## Set fields

Used by REST, WebSocket and MQTT. Several fields can be sent at once; they are sent to the
amp in this order:

| Field | Values | CAT |
|---|---|---|
| `bandMode` | `"AUTO"` / `"MANUAL"` | `BM1` / `BM0` |
| `band` | `"160m"` … `"6m"`, or index 0…10 | `BNxx` (switches to MANUAL) |
| `pa` | `true` / `false` (also 1/0, "ON"/"OFF") | `OP1` / `OP0` |
| `atu` | `true` / `false` | `AT1` / `AT0` |
| `txTimeout` | 1…600 s | `TOn` (stored in the amp) |
| `txKeepAlive` | `true` / `false` | none: stored on the bridge, applied before the other fields (see *TX watchdog*) |
| `backlight` | `true` / `false` | `BL1` / `BL0` (LCD backlight, stored in the amp) |
| `atuMatch` | `{"band": "20m", "type": 1, "l": 18, "c": 7}` or `{"band": "20m", "erase": true}`; as text `20m,1,18,7` or `20m,-` | `AMbb,t,lll,ccc` / `AMbb,-`: stores or erases the tuner setting of that band, which must always be named |
| `atuLive` | `{"band": "20m", "type": 1, "l": 18, "c": 7}` or `{"band": "20m", "off": true}`; as text `20m,1,18,7` or `20m,-` | `APbb,t,lll,ccc` / `APbb,-`: switches the tuner relays without storing, or goes back to the stored setting. `band` must be the band in use, otherwise the amp answers `E1`. Ends by itself on a band change, a tune or an `atuMatch` for this band |
| `tune` | `true` | `TU1` (needs a carrier of 0.5 to 10 W that starts within 2 s) |
| `tx` | `true` / `false` | `TX1` / `TX0` (see below) |
| `power` | `false` | `PS0` (switches the amp off; it cannot be switched on over CAT) |

The amp may refuse with `E3` (busy: during TX or a tune), `E1` (out of range) or `E2`.

## Network TX (keying)

**Locked while the password is still the default `admin`:** every `TX1` over REST, WebSocket or MQTT is then refused
with `network TX is locked: change the default password first` (REST: 403, as set field 400), and PTT follow does not
key. `TX0` always works. `/api/info` shows it as `defaultPassword`; `allowNetTx` there is true only when network TX is
possible, that is when the setting is on and the password is changed.

**`TX1` keys, `TX0` releases.** After a `TX1` from the network (TX API, `tx` set field, raw `TX1;`,
MQTT) the bridge keeps the amp keyed: it repeats `TX1` 2 s before the amp's own timeout (`TO`,
`txTimeout`, default 10 s) runs out, until a `TX0` is sent from any interface, `PS0` switches the
amp off, or the amp stops answering. The state shows this as `txHold`.

### TX watchdog for your own application

With `txHold` the amp's timeout only protects against a failure of the bridge: if the application that sent
`TX1` over REST or MQTT crashes, the bridge keeps the amp keyed. To make the timeout watch the application, switch
the bridge's repeat off with `txKeepAlive: false` (per amp, stored on the bridge, default `true`):

* Each `TX1` is passed to the amp once and starts its timer (`txTimeout`). The application has to repeat `TX1`
  before the timer runs out, for example every third of `txTimeout`. Without a repeat the amp goes back to receive
  by itself. `TX0` still releases at once. `txHold` stays `false`.
* Switching it off while the amp is held ends the repeat at once; the amp releases when its timer runs out,
  unless a client repeats `TX1`.
* PTT follow is not affected: there the bridge is the sender, and it repeats `TX1` only while the radio transmits.
* The web page's *Hold to transmit* button repeats `TX1` itself while it is pressed.

```sh
curl -u admin:<password> -d '{"txTimeout":5,"txKeepAlive":false}' http://openxpa.local/api/amps/1
# while transmitting, every 1-2 s:
curl -u admin:<password> -d '{"on":true}' http://openxpa.local/api/amps/1/tx
```

MQTT: publish `ON` to `base/ampN/tx` repeatedly, `OFF` to release.

### Safety

A WebSocket client (the web page) that disconnects while it holds an amp keyed gets a `TX0`
sent for it. REST and MQTT clients cannot be tracked like that: whoever sends `TX1` there must send
`TX0`, or use the TX watchdog above. `TX1` from the network is refused when `access.allowNetTx` is off or the password is still the default; `TX0` always works.

## REST

| Method | Path | Body | Answer |
|---|---|---|---|
| GET | `/api/info` | | firmware, board, network, DNS server, MQTT status |
| GET | `/api/wstoken` | | `{"token"}` for the WebSocket login |
| GET | `/api/amps` | | array of all amp states |
| GET | `/api/amps/<n>` | | state of amp n |
| POST | `/api/amps/<n>` | set fields, e.g. `{"pa": true, "band": "20m"}` | `{"ok", "results": [...], "state"}`; 409 if a command failed |
| GET | `/api/amps/<n>/tx` | | `{"catTx", "txHold", "ptt", "txTimeout", "txKeepAlive"}` |
| POST | `/api/amps/<n>/tx` | `{"on": true}` (TX1) / `{"on": false}` (TX0) | `{"ok", "results", "catTx", "txHold", "txTimeout", "txKeepAlive"}` |
| DELETE | `/api/amps/<n>/tx` | | TX0 |
| POST | `/api/amps/<n>/cat` | `{"cmd": "RA;"}` | `{"cmd", "status", "reply"}` |
| GET | `/api/rigs` | | array of all radio links, see below |
| GET | `/api/rigs/<n>` | | radio link n |
| POST | `/api/rigs/<n>` | `{"freq": 14074000, "tx": false}` (`freq` also as `"14.074"` MHz or `14074` kHz) | feeds a link of type `external`; 409 for other types |
| GET | `/api/config` | | configuration (passwords empty) |
| PUT | `/api/config` | partial configuration | saved; amps, radio links and MQTT are restarted at once, `rebootRequired` for network changes |
| POST | `/api/reboot` | | |
| POST | `/api/update` | multipart form with `firmware.bin` | installs the bridge firmware and reboots; any network TX is released first |
| POST | `/api/flash/image` | multipart form with the amp's `.xgf` file | stores it on the bridge: `{"ok", "flash"}` |
| GET | `/api/flash` | | amplifier firmware update status, see below |
| POST | `/api/flash/start` | `{"amp": 1, "enterUpdateMode": true}` | starts the update of that amp with the stored file (update mode over CAT first if `enterUpdateMode`); 409 if not possible |
| POST | `/api/flash/cancel` | | cancels a running update |

Each result is `{"cmd": "OP1;", "status": "ok|error|timeout|queue_full|disabled|rejected", "reply": "OP1;", "error": "..."}`.

Behind a reverse proxy that publishes the bridge under a sub-path, put that prefix in front of every path (`/xpa/api/amps/1`, `/xpa/ws`); see *Behind a reverse proxy* in the README.

JSON bodies are accepted with or without `Content-Type: application/json` (plain `curl -d` works).

Example:

```sh
curl -u admin:admin http://openxpa.local/api/amps/1
curl -u admin:admin -X POST -d '{"pa":true,"atu":true}' http://openxpa.local/api/amps/1
curl -u admin:admin -X POST -d '{"cmd":"MT;"}' http://openxpa.local/api/amps/1/cat
```

## Amplifier firmware update

The XPA125B's bootloader receives `.xgf` files with XMODEM-1K on the CAT jack (115200 8N1). Its update mode
is entered over CAT with `UP1` and a challenge token (OpenXPA125B 0.3.2 and later) or at the amp (switch on with PA and BAND held,
then PA = UPDATE). **Entering update mode erases the amp's firmware**: it works again only after a successful
upload, and after a failed one update mode has to be entered by hand. The flow is:

1. `POST /api/flash/image` with the file (multipart). It is kept in the bridge's spare OTA partition
   (max 496 KiB) until another file is uploaded or the bridge's own firmware is updated. A plain
   `firmware.bin` (unencrypted vector table) and sizes that are not a multiple of 16 are refused.
2. `POST /api/flash/start` `{"amp": n, "enterUpdateMode": true}`: the CAT driver of that port pauses. With
   `enterUpdateMode` the bridge sends `UP1;`; the amp arms and answers `UP<token>;` (1000…9999), and the bridge
   sends `UP<token>;` straight back. Only on `UP2;` does the amp enter update mode. Any other answer stops the
   update with nothing erased (`E3` keyed or tuning, `E2` unknown bootloader, `E1` wrong token, `?;` / `UP0;` older
   firmware, or no reply to `UP1`). No reply to the token is reported with `erased` set, since the amp may have
   switched. Without it (default) the user
   enters update mode at the amp. Then the bridge waits up to 5 min for the bootloader's `C` (CRC-16) or NAK
   (8 bit checksum).
3. The bridge sends 1024 byte blocks (the last one padded with 0x1A) and EOT, with up to 10 retries per block,
   then hands the port back to the CAT driver. Port setting changes saved meanwhile are applied afterwards.

Status (`GET /api/flash`, also pushed over the WebSocket):

```json
{"state": "sending", "amp": 1, "image": {"name": "OpenXPA125B.xgf", "size": 61440},
 "blocks": 60, "acked": 21, "progress": 35, "retries": 0, "mode": "crc", "viaCat": true, "erased": true,
 "elapsed": 14, "error": null}
```

`state` is `idle`, `entering` (`UP1` sent; `armed` once the token has been sent back), `waiting` (for the bootloader), `sending`, `finishing` (EOT),
`done` or `failed` (with `error`, also when cancelled). `image` is `null` when no file is stored. `viaCat` tells
whether update mode was entered over CAT; `erased` is true once the amp answered `UP2;` or the bootloader answered: after a
`failed` with `erased` the amp has no firmware and update mode must be entered by hand.

```sh
curl -u admin:admin -F image=@OpenXPA125B.xgf http://openxpa.local/api/flash/image
curl -u admin:admin -d '{"amp":1,"enterUpdateMode":true}' http://openxpa.local/api/flash/start
curl -u admin:admin http://openxpa.local/api/flash
```

### Radio links

```json
{"rig": 1, "name": "IC-7300", "type": "civ", "transport": "serial", "active": true, "connected": true,
 "online": true, "freq": 14074000, "band": "20m", "tx": false, "mode": null,
 "status": "UART2 at 19200 baud", "lastDataMs": 120, "amps": [1]}
```

`connected`: TCP connection up, UART open or UDP port open. `online`: the radio answered recently (polled
types: within 4 poll intervals, at least 3 s; TCI and Flex: while connected; N1MM, external and listen only:
within 15 minutes). `status` is the last message (connect errors, unsupported commands). `amps` are the amps
that follow this link.

Configuration (`/api/config`): each entry of `amps` has `txKeepAlive`, `rig` (0 = none, 1…), `followBand` and `followTx`;
`rigs` is an array with `name`, `type` (`none`, `rigctld`, `tci`, `flex`, `n1mm`, `external`, `kenwood`,
`yaesu`, `civ`, `ft817`), `transport` (`tcp` or `serial`), `host`, `port`, `uart`, `rxPin`, `txPin`, `baud`,
`invert`, `civAddr` (hex text), `channel`, `listenOnly` and `pollMs`. See [radios.md](radios.md).

## WebSocket `/ws`

Login: browsers do not send basic auth on the WebSocket handshake, so get a token with
`GET /api/wstoken` (basic auth) and connect to `/ws?token=<token>`. The token changes at every reboot.
Clients that send an `Authorization: Basic ...` header on the handshake are accepted too.

On connect the server sends `{"type":"info", ...}`, one `{"type":"state","amp":n,"state":{...}}`
per amp, one `{"type":"rig","rig":n,"state":{...}}` per radio link and `{"type":"flash","flash":{...}}`
(amplifier firmware update status). Radio link messages follow every change, at most 5 times a second. After that a state message
is sent whenever something changes (meters, fan and the followed radio's frequency at most every 200 ms per amp, everything else at once),
and a flash message at most 4 times a second while the update status changes.

Requests (the `id` is echoed in the answer):

```json
{"id": 1, "amp": 1, "set": {"pa": true}}
{"id": 2, "amp": 1, "tx": true}
{"id": 3, "amp": 1, "tx": false}
{"id": 4, "amp": 1, "cat": "RL;"}
```

Answer: `{"type":"result","id":1,"amp":1,"ok":true,"results":[...]}` or `{"type":"result","id":..,"error":"..."}`.

## MQTT

Configure under `mqtt` in `/api/config` (`enabled`, `host`, `port`, `user`, `pass`, `baseTopic`).
`base` is `<baseTopic>/<hostname>`, by default `openxpa/openxpa`.

| Topic | Direction | Payload |
|---|---|---|
| `base/status` | out, retained | `online` / `offline` (last will) |
| `base/info` | out, retained | firmware, board, IP |
| `base/ampN/availability` | out, retained | `online` / `offline`: amp answers on CAT |
| `base/ampN/state` | out, retained | state JSON; meters at most once a second |
| `base/ampN/set` | in | set fields as JSON, e.g. `{"pa":true}` |
| `base/ampN/set/<field>` | in | one field as text: `set/pa` `ON`, `set/band` `20m`, `set/bandMode` `AUTO`, `set/tune` `ON`, `set/backlight` `OFF`, `set/txTimeout` `5`, `set/txKeepAlive` `OFF`, `set/atuMatch` `20m,1,18,7`, `set/atuLive` `20m,1,18,7`, `set/power` `OFF` |
| `base/ampN/result` | out | results of set commands, or `{"ok":false,"error":...}` |
| `base/ampN/tx` | in | `ON` = TX1 (held until `OFF`; with `txKeepAlive` off repeat it within `txTimeout`), `OFF` = TX0 |
| `base/ampN/cat` | in | raw CAT command; answer on `base/ampN/cat/reply` |
| `base/rigN/state` | out, retained | radio link N as in `/api/rigs/<n>`, at most 4 times a second |
| `base/rigN/set` | in | link of type `external`: a frequency (`14.074`, `14074`, `14074000`) or `{"freq":14074000,"tx":false}`; errors on `base/rigN/result` |

Send commands **without** the retain flag. Retained commands would be repeated at every reconnect
(a retained `tx` `ON` would key the amp each time the bridge restarts), so the bridge ignores every
command that the broker delivers within 2 s after subscribing and deletes it on the broker (empty
retained message); the serial console logs `ignoring retained command`.

### Home Assistant discovery

With `mqtt.haDiscovery` set, each enabled amp appears as a device (prefix `mqtt.haPrefix`,
default `homeassistant`): sensors for output/input power, SWR, temperature, current, voltage,
fan PWM, fan speed, ALC, tune result, faults and the followed radio's frequency; binary sensors for keyed, PA in line,
protection trip, warning and band mismatch; switches for PA, ATU, LCD backlight and TX keep-alive (*Bridge keeps TX alive*); selects for band and band mode; a number for the CAT TX timeout; and
buttons for tune and power off. Network TX and the amplifier firmware update are deliberately not exposed in Home Assistant or MQTT.
Switching discovery off removes the entities again.
