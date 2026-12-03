# ESP32-OpenXPA125B network API

All HTTP and WebSocket access needs the login (HTTP basic auth, default `admin` / `admin`,
change it with `login <user> <pass>` on the serial console or via `/api/config`).
Amplifiers are numbered from 1. Values are in physical units; `null` means not known yet
(amp offline or not polled yet).

## Amplifier state

```json
{
  "amp": 1, "name": "XPA125B #1", "enabled": true, "online": true,
  "id": "OpenXPA125B", "fw": "0.2.7",
  "power": true, "pa": true, "paInLine": false, "atu": true,
  "bandMode": "AUTO", "band": "20m", "bandIndex": 5,
  "ptt": false, "catTx": false, "txHold": false, "txTimeout": 10,
  "flags": 0, "faults": [], "trip": false, "warning": false,
  "tune": {"state": "ok", "metric": 412, "word": "01A2B3"},
  "meters": {"powerIn": 4.2, "powerOut": 98.5, "swrIn": 1.05, "swrOut": 1.21,
             "temp": 38.5, "current": 15.2, "voltage": 13.62, "alc": 2730},
  "stats": {"replies": 1234, "timeouts": 0, "lastSeenMs": 120}
}
```

`trip` is set when one of the protection flags (bits 0, 1, 3, 4, 5, 6 of `ST`) is set,
`warning` for high power or over temperature. `tune.state` is `none`, `ok`, `running`, `failed`
or `aborted`.

## Set fields

Used by REST, WebSocket and MQTT. Several fields can be sent at once; they are sent to the
amp in this order:

| Field | Values | CAT |
|---|---|---|
| `bandMode` | `"AUTO"` / `"MANUAL"` | `BM1` / `BM0` |
| `band` | `"160m"` … `"6m"`, or index 0…10 | `BNxx` (switches to MANUAL) |
| `pa` | `true` / `false` (also 1/0, "ON"/"OFF") | `OP1` / `OP0` |
| `atu` | `true` / `false` | `AT1` / `AT0` |
| `txTimeout` | 1…600 s | `TOn` |
| `tune` | `true` | `TU1` (needs a carrier < 10 W) |
| `tx` | `true` / `false` | `TX1` / `TX0` (see below) |
| `power` | `false` | `PS0` (switches the amp off; it cannot be switched on over CAT) |

The amp may refuse with `E3` (busy: during TX or a tune), `E1` (out of range) or `E2`.

## Network TX (keying)

**`TX1` keys, `TX0` releases.** After a `TX1` from the network (TX API, `tx` set field, raw `TX1;`,
MQTT) the bridge keeps the amp keyed: it repeats `TX1` 2 s before the amp's own timeout (`TO`,
`txTimeout`, default 10 s) runs out, until a `TX0` is sent from any interface, `PS0` switches the
amp off, or the amp stops answering. The state shows this as `txHold`.

Safety: a WebSocket client (the web page) that disconnects while it holds an amp keyed gets a `TX0`
sent for it. REST and MQTT clients cannot be tracked like that: whoever sends `TX1` there must send
`TX0`. `TX1` from the network is refused when `access.allowNetTx` is off; `TX0` always works.

## REST

| Method | Path | Body | Answer |
|---|---|---|---|
| GET | `/api/info` | | firmware, board, network, MQTT status |
| GET | `/api/wstoken` | | `{"token"}` for the WebSocket login |
| GET | `/api/amps` | | array of all amp states |
| GET | `/api/amps/<n>` | | state of amp n |
| POST | `/api/amps/<n>` | set fields, e.g. `{"pa": true, "band": "20m"}` | `{"ok", "results": [...], "state"}`; 409 if a command failed |
| GET | `/api/amps/<n>/tx` | | `{"catTx", "txHold", "ptt", "txTimeout"}` |
| POST | `/api/amps/<n>/tx` | `{"on": true}` (TX1) / `{"on": false}` (TX0) | `{"ok", "results", "catTx", "txHold", "txTimeout"}` |
| DELETE | `/api/amps/<n>/tx` | | TX0 |
| POST | `/api/amps/<n>/cat` | `{"cmd": "RA;"}` | `{"cmd", "status", "reply"}` |
| GET | `/api/config` | | configuration (passwords empty) |
| PUT | `/api/config` | partial configuration | saved; amps and MQTT are restarted at once, `rebootRequired` for network changes |
| POST | `/api/reboot` | | |
| POST | `/api/update` | multipart form with `firmware.bin` | installs the firmware and reboots; any network TX is released first |

Each result is `{"cmd": "OP1;", "status": "ok|error|timeout|queue_full|disabled|rejected", "reply": "OP1;", "error": "..."}`.

JSON bodies are accepted with or without `Content-Type: application/json` (plain `curl -d` works).

Example:

```sh
curl -u admin:admin http://openxpa.local/api/amps/1
curl -u admin:admin -X POST -d '{"pa":true,"atu":true}' http://openxpa.local/api/amps/1
curl -u admin:admin -X POST -d '{"cmd":"MT;"}' http://openxpa.local/api/amps/1/cat
```

## WebSocket `/ws`

Login: browsers do not send basic auth on the WebSocket handshake, so get a token with
`GET /api/wstoken` (basic auth) and connect to `/ws?token=<token>`. The token changes at every reboot.
Clients that send an `Authorization: Basic ...` header on the handshake are accepted too.

On connect the server sends `{"type":"info", ...}` and one `{"type":"state","amp":n,"state":{...}}`
per amp. After that a state message is sent whenever something changes (meters at most every
200 ms per amp, everything else at once).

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
| `base/ampN/set/<field>` | in | one field as text: `set/pa` `ON`, `set/band` `20m`, `set/bandMode` `AUTO`, `set/tune` `ON`, `set/power` `OFF` |
| `base/ampN/result` | out | results of set commands, or `{"ok":false,"error":...}` |
| `base/ampN/tx` | in | `ON` = TX1 (held until `OFF`), `OFF` = TX0 |
| `base/ampN/cat` | in | raw CAT command; answer on `base/ampN/cat/reply` |

Send commands **without** the retain flag. Retained commands would be repeated at every reconnect
(a retained `tx` `ON` would key the amp each time the bridge restarts), so the bridge ignores every
command that the broker delivers within 2 s after subscribing and deletes it on the broker (empty
retained message); the serial console logs `ignoring retained command`.

### Home Assistant discovery

With `mqtt.haDiscovery` set, each enabled amp appears as a device (prefix `mqtt.haPrefix`,
default `homeassistant`): sensors for output/input power, SWR, temperature, current, voltage,
ALC, tune result and faults; binary sensors for keyed, PA in line, protection trip and warning;
switches for PA and ATU; selects for band and band mode; a number for the CAT TX timeout; and
buttons for tune and power off. Network TX is deliberately not exposed in Home Assistant.
Switching discovery off removes the entities again.
