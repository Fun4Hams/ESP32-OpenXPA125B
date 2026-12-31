#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""XPA125B emulator for the OpenXPA125B CAT protocol (1.1.0, 115200 8N1).

Also emulates the vendor bootloader's XMODEM-1K receiver ('boot' on the
console), to test the bridge's firmware update without an amplifier.

Answers like an amplifier running the OpenXPA125B firmware, so the bridge can be
tested without hardware. Connect an ESP32 amp port to a USB-UART adapter
(ESP TX -> adapter RX, ESP RX -> adapter TX, GND) and run:

    python3 xpa_emulator.py --port /dev/cu.usbserial-XXXX

Without hardware, --pty creates a virtual serial port (macOS/Linux) and prints
its path, e.g. for testing other CAT software.

Type commands on stdin to change the simulation while it runs (see 'help').
Needs pyserial for --port (pip install pyserial).
"""
import argparse
import hashlib
import os
import random
import sys
import threading
import time

BANDS = ["160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m"]
TRIP_MASK = 0x017B
MATCH = (1, 18, 7)        # the simulated antenna's best ATU setting: type, L, C
L_BITS = (21, 1, 4, 3, 2, 22, 23, 0)
LPF = (0, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6)


def atu_word(band, m):
    """relay word stored for a match (type, L, C), 0 if there is none"""
    if not m:
        return 0
    w = (1 << 20 if m[0] else 0) | 1 << (11 - LPF[band])
    for n in range(8):
        w |= (1 << L_BITS[n] if m[1] >> n & 1 else 0) | (1 << (19 - n) if m[2] >> n & 1 else 0)
    return w


class Amp:
    def __init__(self, name="OpenXPA125B", fw="1.1.0"):
        self.lock = threading.RLock()
        self.ident, self.fw = name, fw
        self.power = 1
        self.pa = 0          # OP
        self.atu = 1         # AT
        self.band_mode = 1   # BM 1 = AUTO
        self.band = 5        # BN
        self.radio_band = 5  # band the radio reports in AUTO
        self.timeout = 10    # TO
        self.cat_tx = 0      # TX
        self.cat_tx_until = 0.0
        self.ptt_pin = 0     # rear PTT input (simulated)
        self.drive = 5.0     # W from the radio while it transmits
        self.load_swr = 1.2  # antenna SWR
        self.temp = 28.0
        self.flags = 0
        self.forced_flags = 0
        self.tune_state = 0
        self.tune_end = 0.0
        self.tune_metric = 0
        self.tune_wait = 0.0     # waiting for the carrier until then, 0 = tune has started
        self.carrier_seen = 0.0  # last time the radio sent a carrier during a tune
        self.atu_mem = {}        # band -> (type, L, C)
        self.live = None         # AP: (band, (type, L, C)), used instead of atu_mem, never stored
        self.am_old = False      # 'am old': firmware before 0.3.3
        self.ap_old = False      # 'ap old': firmware before 1.1.0
        self.peak = {"po": 0.0, "pi": 0.0, "so": 1.0, "si": 1.0}
        self.no_answer = False
        self.log = False
        self.backlight = 1   # BL
        self.fan_stuck = False
        self.boot = None     # Bootloader while in update mode
        self.enter_boot = False  # UP1 accepted: start the bootloader after the reply
        self.up_reply = "UP1;"   # 'up e2' / 'up old' / 'up e1' simulate refusals
        self.up_token = None     # armed by UP1: (token, deadline)

    # -- simulation -------------------------------------------------------
    def keyed(self):
        return bool(self.ptt_pin or self.cat_tx)

    def pa_in_line(self):
        return self.keyed() and self.pa == 1 and not (self.flags & TRIP_MASK)

    def swr(self):
        """SWR at the tuner input: 1.05 with the best match, worse the further away from it"""
        m = (self.live[1] if self.live else self.atu_mem.get(self.band)) if self.atu else None
        if not m or m[1:] == (0, 0):
            return self.load_swr
        return min(1.05 + 0.05 * (abs(m[1] - MATCH[1]) + abs(m[2] - MATCH[2])) + (1.0 if m[0] != MATCH[0] else 0), 9.99)

    def tune_tick(self, now):
        carrier = self.keyed() and self.drive >= 0.5
        if carrier:
            self.carrier_seen = now
        if self.tune_wait:
            if carrier and self.drive >= 10:
                self.tune_state = 4
            elif carrier:
                self.tune_wait, self.tune_end = 0.0, now + 3.0
                self.atu = 1
                self.live = None  # the search moves the relays
            elif now >= self.tune_wait:
                self.tune_state = 5
        elif now - self.carrier_seen > 0.5:
            self.tune_state, self.tune_metric = 5, 100000
        elif now >= self.tune_end:
            if self.load_swr > 3.0:  # nothing stored, the previous match stays
                self.tune_state, self.tune_metric = 3, 900 + random.randint(0, 200)
            else:
                self.tune_state, self.tune_metric = 1, int(150 + self.load_swr * 150)
                self.atu_mem[self.band] = MATCH
        if self.tune_state != 2:
            print("[emu] tune finished:", self.tune_state)

    def tick(self):
        with self.lock:
            now = time.time()
            if self.cat_tx and now > self.cat_tx_until:
                self.cat_tx = 0
                print("[emu] CAT TX timeout, back to RX")
            if self.band_mode == 1 and not self.keyed():
                self.band = self.radio_band
            self.check_live()
            if self.tune_state == 2:
                self.tune_tick(now)
            if not self.keyed():
                self.flags &= ~TRIP_MASK  # trips clear when PTT is released
            pi = self.drive if self.keyed() else 0.0
            if self.pa_in_line():
                po = min(pi * 11.0, 125.0)
                if pi > 10.0:
                    self.flags |= 0x0040  # over driving
                if self.load_swr > 3.0 and not self.atu:
                    self.flags |= 0x0002  # high SWR
            else:
                po = pi
            self.temp += (0.01 if self.pa_in_line() else -0.005) * (1 if self.temp > 25 else 0)
            self.flags = (self.flags & ~0x0084) | (0x0004 if po > 110 else 0) | (0x0080 if self.temp > 70 else 0)
            self.flags |= self.forced_flags
            swr_out = 1.0 if po == 0 else self.swr()
            for k, v in (("po", po), ("pi", pi), ("so", swr_out), ("si", 1.05 if pi else 1.0)):
                self.peak[k] = max(v, self.peak[k] * 0.8)

    def check_live(self):
        if self.live and self.live[0] != self.band:  # a band change ends the live setting
            self.live = None

    def fan(self):
        """(duty 0.1 %, ccr, rpm, pulses/s x10): off below 35 degC, full at 60 degC, 35 % while keyed"""
        duty = int(min(max((self.temp - 35.0) / 25.0, 0.0), 1.0) * 1000)
        if self.keyed():
            duty = max(duty, 350)
        rpm = 0 if self.fan_stuck else int(duty * 3.6)
        return duty, duty * 5, rpm, rpm * 2 * 10 // 60

    def meters(self):
        po, pi = self.peak["po"], self.peak["pi"]
        cur = 0.01 + (po / (13.6 * 0.55) if self.pa_in_line() else 0)
        volt = 13.77 - cur * 0.02
        return {
            "AL": 2730, "SI": int(self.peak["si"] * 100), "SO": int(self.peak["so"] * 100),
            "PI": int(pi * 10), "PO": int(po * 10), "TP": int(self.temp * 10),
            "CU": int(cur * 100), "VO": int(volt * 100),
        }

    # -- protocol ---------------------------------------------------------
    def handle(self, line):
        """line without terminator, spaces removed, upper case"""
        with self.lock:
            if len(line) < 2 or not line[:2].isalpha():
                return "?;"
            c, p = line[:2], line[2:]
            busy = self.keyed() or self.tune_state == 2
            self.check_live()

            def onoff(attr, allow_busy=False):
                if p == "":
                    return "%s%d;" % (c, getattr(self, attr))
                if p not in ("0", "1"):
                    return "E1;"
                if busy and not allow_busy:
                    return "E3;"
                setattr(self, attr, int(p))
                return "%s%s;" % (c, p)

            m = self.meters()
            if c == "ID" and p == "":
                return "ID%s;" % self.ident
            if c == "FV" and p == "":
                return "FV%s;" % self.fw
            if c == "PS":
                if p == "":
                    return "PS1;"
                if p == "0":
                    print("[emu] PS0: amplifier switches off (stops answering)")
                    self.no_answer = True
                    return "PS0;"
                return "E1;"
            if c == "OP":
                return onoff("pa")
            if c == "AT":
                return onoff("atu")
            if c == "BM":
                return onoff("band_mode")
            if c == "PE" and p == "":
                return "PE%d;" % self.pa_in_line()
            if c == "BN":
                if p == "":
                    return "BN%02d;" % self.band
                if not p.isdigit() or not 0 <= int(p) <= 10:
                    return "E1;"
                if busy:
                    return "E3;"
                self.band, self.band_mode = int(p), 0
                return "BN%02d;" % self.band
            if c == "TU":
                if p == "":
                    return "TU%d;" % self.tune_state
                if p != "1":
                    return "E1;"
                if self.tune_state == 2:
                    return "E3;"
                self.tune_state, self.tune_wait = 2, time.time() + 2.0
                return "TU2;"
            if c == "AM" and not self.am_old:
                return self.atu_memory(p)
            if c == "AP" and not self.am_old and not self.ap_old:
                return self.atu_live(p)
            if c == "TR" and p == "":
                return "TR%d,%d,%06X;" % (self.tune_state, self.tune_metric, atu_word(self.band, self.atu_mem.get(self.band)))
            if c in m and p == "":
                return "%s%d;" % (c, m[c])
            if c == "MT" and p == "":
                return "MT%s;" % ",".join(str(m[k]) for k in ("AL", "SI", "SO", "PI", "PO", "TP", "CU", "VO"))
            if c == "ST" and p == "":
                return "ST%04X;" % self.flags
            if c == "TX":
                if p == "":
                    return "TX%d;" % self.cat_tx
                if p == "1":
                    self.cat_tx, self.cat_tx_until = 1, time.time() + self.timeout
                    return "TX1;"
                if p == "0":
                    self.cat_tx = 0
                    return "TX0;"
                return "E1;"
            if c == "TO":
                if p == "":
                    return "TO%03d;" % self.timeout
                if not p.isdigit() or not 1 <= int(p) <= 600:
                    return "E1;"
                self.timeout = int(p)
                return "TO%03d;" % self.timeout
            armed, self.up_token = self.up_token, None  # any command disarms
            if armed and time.time() > armed[1]:
                print("[emu] UP: armed timeout (5 s), disarmed")
                armed = None
            if c == "UP":
                if self.up_reply == "?;":
                    return "?;"
                if p == "":
                    if armed:
                        self.up_token = armed
                        return "UP%d;" % armed[0]
                    return "UP1;" if self.up_reply != "E2;" else "UP0;"
                if busy:
                    return "E3;"
                if p == "1":
                    if self.up_reply == "E2;":
                        return "E2;"
                    self.up_token = (random.randint(1000, 9999), time.time() + 5.0)
                    print("[emu] UP1: FW UPDATE ARMED, token %d" % self.up_token[0])
                    return "UP%d;" % self.up_token[0]
                if armed and p.isdigit() and int(p) == armed[0] and self.up_reply != "E1;":
                    print("[emu] UP%s: token ok, rebooting into the bootloader's update mode" % p)
                    self.enter_boot = True
                    return "UP2;"
                if armed:
                    print("[emu] UP%s: wrong token, disarmed" % p)
                return "E1;"
            if c == "BL":
                return onoff("backlight", allow_busy=True)
            if c == "FP" and p == "":
                d, ccr, _, _ = self.fan()
                return "FP%d,%d;" % (d, ccr)
            if c == "FR" and p == "":
                _, _, rpm, pulses = self.fan()
                return "FR%d,%d;" % (rpm, pulses)
            if c == "PT" and p == "":
                return "PT%d;" % self.keyed()
            if c == "RA" and p == "":
                return "RA" + ",".join("%04d" % random.randint(0, 4095) for _ in range(12)) + ";"
            if c == "RL" and p == "":
                return "RL%06X;" % (1 << min(self.band, 6))
            return "?;"

    def atu_locked(self):
        return self.tune_state == 2 or self.keyed() and (self.pa or self.drive >= 10)

    def atu_live(self, p):
        """AP; AP<bb>,<t>,<l>,<c>; AP<bb>,-;"""
        if p:
            f = p.split(",")
            off = len(f) == 2 and f[1] == "-"
            if len(f) != (2 if off else 4) or not all(x.isdigit() for x in (f[:1] if off else f)):
                return "?;"
            m = None if off else tuple(int(x) for x in f[1:])
            if int(f[0]) != self.band or m and (m[0] > 1 or max(m) > 255):
                return "E1;"
            if m or self.live:
                if self.atu_locked():
                    return "E3;"
                self.live = (self.band, m) if m else None
        return "AP%02d,%d,%03d,%03d;" % ((self.band,) + self.live[1]) if self.live else "AP%02d,-;" % self.band

    def atu_memory(self, p):
        """AM; AM<bb>; AM<bb>,<t>,<l>,<c>; AM<bb>,-;"""
        f = p.split(",") if p else []
        erase = len(f) == 2 and f[1] == "-"
        if len(f) > 4 or not all(x.isdigit() for x in (f[:1] if erase else f)):
            return "?;"
        band = int(f[0]) if f else self.band
        if band > 10:
            return "E1;"
        if len(f) == 4:
            m = tuple(int(x) for x in f[1:])
            if m[0] > 1 or max(m) > 255:
                return "E1;"
        elif len(f) > 1 and not erase:
            return "?;"
        if len(f) > 1:
            if self.atu_locked():
                return "E3;"
            if band == self.band:
                self.live = None
            if erase:
                self.atu_mem.pop(band, None)
            else:
                self.atu_mem[band] = m
        m = self.atu_mem.get(band)
        return "AM%02d,%d,%03d,%03d;" % ((band,) + m) if m else "AM%02d,-;" % band


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else crc << 1
        crc &= 0xFFFF
    return crc


class Bootloader:
    """XMODEM(-1K) receiver like the vendor bootloader: erases, then asks with 'C'
    once a second, ACKs good blocks, writes the file at EOT and 'reboots'."""
    SOH, STX, EOT, ACK, NAK, CAN = 0x01, 0x02, 0x04, 0x06, 0x15, 0x18

    def __init__(self, amp, write, out, nak_every=0, checksum=False):
        self.amp, self.write, self.out = amp, write, out
        self.nak_every, self.checksum = nak_every, checksum
        self.buf = bytearray()
        self.data = bytearray()
        self.expect = 1
        self.started = False
        self.naked = set()
        self.ready_at = time.time() + 3.0  # "erasing"
        self.last_c = 0.0
        self.give_up = time.time() + 120
        print("[boot] bootloader: erasing application (3 s), then waiting for XMODEM")

    def tick(self):
        now = time.time()
        if self.started or now < self.ready_at:
            return
        if now > self.give_up:
            print("[boot] nothing received (application erased: 'boot' again)")
            self.amp.boot = None
            return
        if now - self.last_c >= 1.0:
            self.last_c = now
            self.write(bytes([self.NAK]) if self.checksum else b"C")

    def feed(self, data):
        if time.time() < self.ready_at:
            return
        self.buf += data
        while self.buf:
            h = self.buf[0]
            if h == self.EOT:
                del self.buf[0]
                self.finish()  # write the file first, then acknowledge
                self.write(bytes([self.ACK]))
                return
            if h == self.CAN:
                if len(self.buf) >= 2 and self.buf[1] == self.CAN:
                    print("[boot] transfer cancelled by the sender (application erased: 'boot' again)")
                    self.amp.boot = None
                    return
                if len(self.buf) < 2:
                    return
                del self.buf[0]
                continue
            if h not in (self.SOH, self.STX):
                del self.buf[0]  # line noise
                continue
            size = 1024 if h == self.STX else 128
            total = 3 + size + (1 if self.checksum else 2)
            if len(self.buf) < total:
                return
            pkt, self.buf = bytes(self.buf[:total]), self.buf[total:]
            self.started = True
            self.block(pkt, size)

    def block(self, pkt, size):
        n, inv, payload = pkt[1], pkt[2], pkt[3:3 + size]
        if self.checksum:
            ok = sum(payload) & 0xFF == pkt[-1]
        else:
            ok = crc16(payload) == (pkt[-2] << 8 | pkt[-1])
        if n != (~inv & 0xFF) or not ok:
            print("[boot] block %d: bad header or CRC, NAK" % n)
            self.write(bytes([self.NAK]))
            return
        if n == ((self.expect - 1) & 0xFF):
            self.write(bytes([self.ACK]))  # repeated block (our ACK was lost)
            return
        if n != (self.expect & 0xFF):
            print("[boot] block %d out of sequence (expected %d), cancel" % (n, self.expect & 0xFF))
            self.write(bytes([self.CAN, self.CAN]))
            self.amp.boot = None
            return
        if self.nak_every and self.expect % self.nak_every == 0 and self.expect not in self.naked:
            self.naked.add(self.expect)
            print("[boot] block %d: NAK on purpose (test)" % self.expect)
            self.write(bytes([self.NAK]))
            return
        self.data += payload
        self.expect += 1
        if (self.expect - 1) % 50 == 0:
            print("[boot] %d blocks received" % (self.expect - 1))
        self.write(bytes([self.ACK]))

    def finish(self):
        data = bytes(self.data).rstrip(b"\x1a")  # padding of the last block
        with open(self.out, "wb") as f:
            f.write(data)
        print("[boot] done: %d blocks, %d bytes (padding removed) -> %s, sha256 %s"
              % (self.expect - 1, len(data), self.out, hashlib.sha256(data).hexdigest()))
        print("[boot] starting the new firmware")
        self.amp.boot = None
        self.amp.no_answer = False


class Parser:
    def __init__(self, amp, write):
        self.amp, self.write, self.buf, self.overflow = amp, write, "", False

    def feed(self, data):
        if self.amp.boot:
            self.amp.boot.feed(data)
            return
        for ch in data.decode("ascii", "replace"):
            if ch in ";\r\n":
                if self.overflow:
                    if not self.amp.no_answer:
                        self.reply("?;")
                elif self.buf:
                    self.line(self.buf)
                self.buf, self.overflow = "", False
            elif ch != " " and not self.overflow:
                self.buf += ch.upper()
                if len(self.buf) > 32:
                    self.buf, self.overflow = "", True

    def line(self, line):
        if self.amp.no_answer:
            return
        self.reply(self.amp.handle(line), line)
        if self.amp.enter_boot:
            self.amp.enter_boot = False
            self.amp.no_answer = True
            self.amp.boot = Bootloader(self.amp, self.write, self.amp.fw_out)

    def reply(self, r, req=None):
        if self.amp.log and req:
            print("[emu] %s; -> %s" % (req, r))
        self.write(r.encode())


HELP = """commands:
  ptt on|off      rear PTT input (radio transmits)
  drive <W>       radio drive power while keyed (default 5)
  swr <x>         antenna SWR (default 1.2; > 3 makes a tune fail)
  band <0..10>    band the radio reports in AUTO mode
  temp <C>        heatsink temperature
  fault <hex>     force fault flags (e.g. 2 = high SWR, 100 = control stalled), 'fault 0' clears
  am old|ok       firmware before 0.3.3 (AM and AP answer ?;) / normal
  ap old|ok       firmware before 1.1.0 (AP answers ?;) / normal
  fan stuck|ok    tacho reads 0 (fan blocked) / normal
  up ok|e2|e1|old answer to UP: arm with a token / refuse with E2 / reject the token
                  with E1 / old firmware (?;)
  boot [nak N] [checksum]
                  start the bootloader's XMODEM update (like PA+BAND+POWER, then PA);
                  'nak N' rejects every Nth block once, 'checksum' asks with NAK
                  instead of 'C'. The received file goes to --fw-out.
  off / on        stop / resume answering (simulates power off / unplugged)
  log on|off      print every command
  state           show the simulated state
  quit"""


def console(amp):
    print(HELP)
    for raw in sys.stdin:
        w = raw.split()
        if not w:
            continue
        try:
            with amp.lock:
                if w[0] == "ptt":
                    amp.ptt_pin = int(w[1] == "on")
                elif w[0] == "drive":
                    amp.drive = float(w[1])
                elif w[0] == "swr":
                    amp.load_swr = float(w[1])
                elif w[0] == "band":
                    amp.radio_band = int(w[1])
                elif w[0] == "temp":
                    amp.temp = float(w[1])
                elif w[0] == "fault":
                    amp.forced_flags = int(w[1], 16)
                    amp.flags = amp.forced_flags
                elif w[0] == "up":
                    amp.up_reply = {"ok": "UP1;", "e2": "E2;", "e1": "E1;", "old": "?;"}[w[1]]
                elif w[0] == "am":
                    amp.am_old = w[1] == "old"
                elif w[0] == "ap":
                    amp.ap_old = w[1] == "old"
                elif w[0] == "fan":
                    amp.fan_stuck = w[1] == "stuck"
                elif w[0] == "boot":
                    nak = int(w[w.index("nak") + 1]) if "nak" in w else 0
                    amp.no_answer = True
                    amp.boot = Bootloader(amp, amp.write, amp.fw_out, nak, "checksum" in w)
                elif w[0] == "off":
                    amp.no_answer = True
                elif w[0] == "on":
                    amp.no_answer = False
                elif w[0] == "log":
                    amp.log = w[1] == "on"
                elif w[0] == "state":
                    print("band %s %s, PA %d (in line %d), ATU %d, keyed %d (CAT %d), tune %d, flags %04X, "
                          "backlight %d, fan %s, meters %s"
                          % (BANDS[amp.band], "AUTO" if amp.band_mode else "MANUAL", amp.pa, amp.pa_in_line(),
                             amp.atu, amp.keyed(), amp.cat_tx, amp.tune_state, amp.flags, amp.backlight,
                             amp.fan(), amp.meters()))
                elif w[0] == "quit":
                    os._exit(0)
                else:
                    print(HELP)
        except (IndexError, ValueError):
            print("bad arguments")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port of a USB-UART adapter")
    ap.add_argument("--pty", action="store_true", help="create a virtual serial port instead")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--log", action="store_true", help="print every command")
    ap.add_argument("--no-console", action="store_true", help="do not read commands from stdin")
    ap.add_argument("--fw-out", default="xpa_received.xgf", help="where 'boot' writes the received update file")
    ap.add_argument("--boot", action="store_true", help="start in the bootloader's XMODEM update mode")
    a = ap.parse_args()
    if not a.port and not a.pty:
        ap.error("give --port or --pty")

    amp = Amp()
    amp.log = a.log
    amp.fw_out = a.fw_out

    if a.pty:
        import pty
        import tty
        master, slave = pty.openpty()
        tty.setraw(slave)
        print("[emu] virtual serial port:", os.ttyname(slave), flush=True)
        read = lambda: os.read(master, 256)  # noqa: E731
        write = lambda b: os.write(master, b)  # noqa: E731
    else:
        import serial
        ser = serial.Serial(a.port, a.baud, timeout=0.05)
        print("[emu] listening on %s at %d baud" % (a.port, a.baud))
        read = lambda: ser.read(256)  # noqa: E731
        write = ser.write

    parser = Parser(amp, write)
    amp.write = write
    if a.boot:
        amp.no_answer = True
        amp.boot = Bootloader(amp, write, a.fw_out)

    def ticker():
        while True:
            amp.tick()
            boot = amp.boot
            if boot:
                boot.tick()
            time.sleep(0.05)

    threading.Thread(target=ticker, daemon=True).start()
    if not a.no_console:
        threading.Thread(target=console, args=(amp,), daemon=True).start()
    while True:
        data = read()
        if data:
            parser.feed(data)


if __name__ == "__main__":
    main()
