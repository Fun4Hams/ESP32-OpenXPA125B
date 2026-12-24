#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check an ESP32-OpenXPA125B bridge over the network.

Read-only by default: info, state of all amps, raw CAT reads (ID FV MT ST TR),
the web page and a few seconds of WebSocket updates. Only Python's standard
library is needed, also for the MQTT check.

    python3 bridge_test.py --host openxpa.local --user admin --password admin
    python3 bridge_test.py --host openxpa.local --mqtt broker.local     # also watch MQTT

--write toggles the ATU of each online amp and sets it back (the amp must not
be keyed). --tx keys amp 1 with TX1 for TO + 3 s (about 13 s; the bridge has to
rekey before the amp's timeout) and releases it with TX0, then switches the TX
keep-alive off, checks that a single TX1 ends by itself, and restores it:
ONLY use it with the emulator or into a dummy load.
"""
import argparse
import base64
import gzip
import json
import os
import socket
import struct
import sys
import time
import urllib.error
import urllib.request

ok_count = 0
fail_count = 0


def report(ok, what, detail=""):
    global ok_count, fail_count
    if ok:
        ok_count += 1
    else:
        fail_count += 1
    print("%s %s%s" % ("PASS" if ok else "FAIL", what, (": " + detail) if detail else ""))


class Bridge:
    def __init__(self, host, user, password):
        self.host = host
        self.auth = "Basic " + base64.b64encode(("%s:%s" % (user, password)).encode()).decode()

    def req(self, method, path, body=None, raw=False):
        data = json.dumps(body).encode() if body is not None else None
        r = urllib.request.Request("http://%s%s" % (self.host, path), data=data, method=method)
        r.add_header("Authorization", self.auth)
        if data is not None:
            r.add_header("Content-Type", "application/json")
        try:
            with urllib.request.urlopen(r, timeout=5) as resp:
                content = resp.read()
                if resp.headers.get("Content-Encoding") == "gzip":
                    content = gzip.decompress(content)
                return resp.status, (content if raw else json.loads(content or b"null"))
        except urllib.error.HTTPError as e:
            content = e.read()
            try:
                return e.code, json.loads(content)
            except ValueError:
                return e.code, content.decode(errors="replace")
        except (urllib.error.URLError, socket.timeout, TimeoutError, ConnectionError) as e:
            # one slow or lost request must not abort the whole run
            return 0, {"error": "no answer: %s" % getattr(e, "reason", e)}

    def cat(self, amp, cmd):
        return self.req("POST", "/api/amps/%d/cat" % amp, {"cmd": cmd})

    # minimal WebSocket client (text frames only)
    def ws_collect(self, seconds, send=None):
        s = socket.create_connection((self.host, 80), timeout=5)
        key = base64.b64encode(os.urandom(16)).decode()
        s.sendall(("GET /ws HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nAuthorization: %s\r\n\r\n"
                   % (self.host, key, self.auth)).encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = s.recv(1)
            if not chunk:
                raise IOError("connection closed during handshake")
            head += chunk
        status = head.split(b"\r\n")[0].decode()
        if " 101 " not in status:
            raise IOError("handshake failed: " + status)

        def send_text(txt):
            payload = txt.encode()
            mask = os.urandom(4)
            hdr = bytes([0x81])
            n = len(payload)
            hdr += bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n)
            s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

        def recv_exact(n):
            buf = b""
            while len(buf) < n:
                c = s.recv(n - len(buf))
                if not c:
                    raise IOError("closed")
                buf += c
            return buf

        if send:
            for m in send:
                send_text(json.dumps(m))
        msgs = []
        end = time.time() + seconds
        s.settimeout(0.5)
        while time.time() < end:
            try:
                b1, b2 = recv_exact(2)
            except socket.timeout:
                continue
            n = b2 & 0x7F
            if n == 126:
                n = struct.unpack(">H", recv_exact(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", recv_exact(8))[0]
            payload = recv_exact(n)
            if b1 & 0x0F == 1:
                msgs.append(json.loads(payload))
            elif b1 & 0x0F == 8:
                break
        s.close()
        return msgs


def mqtt_collect(host, port, user, password, topics, seconds):
    """Minimal MQTT 3.1.1 subscriber (standard library only): returns {topic: payload}
    of the retained and live messages received within 'seconds'."""
    def enc_str(x):
        b = x.encode()
        return struct.pack(">H", len(b)) + b

    def enc_len(n):
        out = b""
        while True:
            d, n = n % 128, n // 128
            out += bytes([d | (0x80 if n else 0)])
            if not n:
                return out

    s = socket.create_connection((host, port), timeout=5)
    flags = 0x02 | (0x80 if user else 0) | (0x40 if user and password else 0)
    body = enc_str("MQTT") + bytes([4, flags]) + struct.pack(">H", 30) + enc_str("bridge-test-%d" % os.getpid())
    if user:
        body += enc_str(user)
        if password:
            body += enc_str(password)
    s.sendall(bytes([0x10]) + enc_len(len(body)) + body)

    def read_packet():
        h = s.recv(1)
        if not h:
            raise IOError("broker closed the connection")
        n, mult = 0, 1
        while True:
            d = s.recv(1)[0]
            n += (d & 127) * mult
            mult *= 128
            if not d & 128:
                break
        data = b""
        while len(data) < n:
            c = s.recv(n - len(data))
            if not c:
                raise IOError("closed")
            data += c
        return h[0], data

    t, d = read_packet()
    if t != 0x20 or d[1] != 0:
        raise IOError("connect refused (code %d)" % (d[1] if len(d) > 1 else -1))
    sub = struct.pack(">H", 1) + b"".join(enc_str(tp) + b"\x00" for tp in topics)
    s.sendall(bytes([0x82]) + enc_len(len(sub)) + sub)
    seen = {}
    end = time.time() + seconds
    s.settimeout(0.5)
    while time.time() < end:
        try:
            t, d = read_packet()
        except socket.timeout:
            continue
        if t >> 4 == 3:  # PUBLISH
            tl = struct.unpack(">H", d[:2])[0]
            topic = d[2:2 + tl].decode(errors="replace")
            pos = 2 + tl + (2 if (t >> 1) & 3 else 0)
            seen[topic] = d[pos:]
    s.sendall(b"\xe0\x00")  # DISCONNECT
    s.close()
    return seen


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="openxpa.local")
    ap.add_argument("--user", default="admin")
    ap.add_argument("--password", default="admin")
    ap.add_argument("--write", action="store_true", help="toggle the ATU and set it back")
    ap.add_argument("--tx", action="store_true", help="key amp 1 for TO + 3 s (emulator / dummy load only)")
    ap.add_argument("--mqtt", metavar="BROKER", help="watch the bridge's MQTT topics for 5 s")
    ap.add_argument("--mqtt-port", type=int, default=1883)
    ap.add_argument("--mqtt-user")
    ap.add_argument("--mqtt-password")
    a = ap.parse_args()
    b = Bridge(a.host, a.user, a.password)

    st, info = b.req("GET", "/api/info")
    report(st == 200, "GET /api/info", "" if st == 200 else str(info))
    if st != 200:
        return 1
    print("     firmware %s on %s, %s, network: %s, mqtt: %s"
          % (info["firmware"], info["board"], info["ip"], info["network"], info["mqtt"]))

    st, amps = b.req("GET", "/api/amps")
    report(st == 200 and isinstance(amps, list), "GET /api/amps", "%d amps" % len(amps))
    online = [x["amp"] for x in amps if x.get("online")]
    for x in amps:
        m = x.get("meters", {})
        print("     amp%d %-14s %-8s %s %s band %s %s, PA %s, ATU %s, %s V, %s C, faults %s"
              % (x["amp"], x["name"], "online" if x["online"] else ("offline" if x["enabled"] else "disabled"),
                 x.get("id") or "", x.get("fw") or "", x.get("band"), x.get("bandMode"), x.get("pa"),
                 x.get("atu"), m.get("voltage"), m.get("temp"), x.get("faults")))
    report(len(online) > 0, "at least one amplifier online", ",".join(map(str, online)) or "none")

    for n in online:
        for cmd in ("ID;", "FV;", "MT;", "ST;", "TR;"):
            st, r = b.cat(n, cmd)
            good = st == 200 and r.get("status") == "ok" and r.get("reply", "").startswith(cmd[:2])
            report(good, "amp%d CAT %s" % (n, cmd), r.get("reply") if isinstance(r, dict) else str(r))
        st, r = b.req("POST", "/api/amps/%d" % n, {"band": "99m"})
        report(st == 400, "amp%d invalid set is refused" % n, r.get("error", "") if isinstance(r, dict) else "")

    st, page = b.req("GET", "/", raw=True)
    report(st == 200 and b"OpenXPA125B" in page, "web page", "%d bytes" % len(page) if st == 200 else str(st))

    try:
        msgs = b.ws_collect(3)
        types = [m.get("type") for m in msgs]
        report("info" in types and types.count("state") >= len(amps), "WebSocket",
               "%d messages in 3 s (%d state)" % (len(msgs), types.count("state")))
    except Exception as e:  # noqa: BLE001
        report(False, "WebSocket", str(e))

    if a.write:
        for n in online:
            st, s0 = b.req("GET", "/api/amps/%d" % n)
            atu = bool(s0.get("atu"))
            st1, r1 = b.req("POST", "/api/amps/%d" % n, {"atu": not atu})
            time.sleep(0.5)
            st2, r2 = b.req("POST", "/api/amps/%d" % n, {"atu": atu})
            report(st1 == 200 and st2 == 200 and r2["state"]["atu"] == atu, "amp%d toggle ATU and back" % n,
                   "%s -> %s -> %s" % (atu, r1.get("state", {}).get("atu"), r2.get("state", {}).get("atu")))

    if a.tx:
        if not info.get("allowNetTx"):
            report(False, "TX test", "network TX is locked: change the default password first"
                   if info.get("defaultPassword") else "network TX is disabled in the settings")
        elif 1 not in online:
            report(False, "TX test", "amp 1 offline")
        else:
            def snap(t0):
                _, s = b.req("GET", "/api/amps/1")
                _, tx = b.cat(1, "TX;")
                _, pt = b.cat(1, "PT;")
                print("     %4.1f s  txHold=%-5s catTx=%-5s ptt=%-5s paInLine=%-5s flags=%s  raw %s %s"
                      % (time.time() - t0, s.get("txHold"), s.get("catTx"), s.get("ptt"), s.get("paInLine"),
                         s.get("flags"), tx.get("reply"), pt.get("reply")))
                return s

            _, s0 = b.req("GET", "/api/amps/1")
            keep = s0.get("txKeepAlive")  # None before bridge 0.2.3
            if keep is False:
                b.req("POST", "/api/amps/1", {"txKeepAlive": True})
            hold_s = (s0.get("txTimeout") or 10) + 3  # longer than TO: the bridge must rekey
            t0 = time.time()
            st, r = b.req("POST", "/api/amps/1/tx", {"on": True})
            print("     POST tx on  -> %d %s" % (st, json.dumps(r)))
            samples = []
            while time.time() - t0 < hold_s:
                samples.append(bool(snap(t0).get("ptt")))
                time.sleep(1.0)
            st2, r2 = b.req("POST", "/api/amps/1/tx", {"on": False})
            print("     POST tx off -> %d %s" % (st2, json.dumps(r2)))
            time.sleep(0.5)
            s_end = snap(t0)
            report(st == 200 and samples and all(samples[1:]), "amp1 stays keyed for %d s (TO %s s, bridge rekeys)"
                   % (hold_s, s0.get("txTimeout")), "%d of %d samples keyed" % (sum(samples), len(samples)))
            report(st2 == 200 and not s_end.get("ptt") and not s_end.get("catTx"), "amp1 released with TX0")
            if s_end.get("ptt") or s_end.get("catTx"):
                b.req("DELETE", "/api/amps/1/tx")

            if keep is not None:
                # keep-alive off: a single TX1 must fall back by the amp's timeout
                st, r = b.req("POST", "/api/amps/1", {"txKeepAlive": False})
                report(st == 200 and r["state"].get("txKeepAlive") is False, "amp1 TX keep-alive off")
                b.req("POST", "/api/amps/1/tx", {"on": True})
                time.sleep(0.6)
                keyed = bool(snap(time.time()).get("ptt"))
                time.sleep((s0.get("txTimeout") or 10) + 1)
                dropped = not snap(time.time()).get("ptt")
                report(keyed and dropped, "amp1 releases by its timeout without a repeated TX1",
                       "keyed %s, released %s" % (keyed, dropped))
                b.req("DELETE", "/api/amps/1/tx")
                b.req("POST", "/api/amps/1", {"txKeepAlive": keep})

    if a.mqtt:
        try:
            seen = mqtt_collect(a.mqtt, a.mqtt_port, a.mqtt_user, a.mqtt_password,
                                ["openxpa/#", "homeassistant/+/+/+/config"], 5)
        except Exception as e:  # noqa: BLE001
            report(False, "MQTT", str(e))
        else:
            bridge = sorted(t for t in seen if t.startswith("openxpa/"))
            ha = sorted(t for t in seen if t.startswith("homeassistant/") and seen[t])
            report(any(t.endswith("/status") and seen[t] == b"online" for t in bridge), "MQTT bridge status online",
                   "%d bridge topics" % len(bridge))
            for t in bridge:
                print("     %s  %s" % (t, seen[t][:70].decode(errors="replace")))
            n_amps = len([x for x in amps if x.get("enabled")])
            report(not ha or len(ha) % 27 == 0, "Home Assistant discovery",
                   "%d entities (%s)" % (len(ha), "off" if not ha else "%d per amp, %d amps" % (27, len(ha) // 27)))
            for t in ha[:3]:
                print("     %s" % t)
            if n_amps and ha and len(ha) // 27 != n_amps:
                print("     note: %d enabled amps but discovery for %d" % (n_amps, len(ha) // 27))

    print("\n%d passed, %d failed" % (ok_count, fail_count))
    return 1 if fail_count else 0


if __name__ == "__main__":
    sys.exit(main())
