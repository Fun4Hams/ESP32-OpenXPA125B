#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""XPA125B emulator for the OpenXPA125B CAT protocol (v0.2, 115200 8N1).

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
import os
import random
import sys
import threading
import time

BANDS = ["160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m"]
TRIP_MASK = 0x007B


class Amp:
    def __init__(self, name="OpenXPA125B", fw="0.2.7"):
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
        self.atu_mem = {}
        self.peak = {"po": 0.0, "pi": 0.0, "so": 1.0, "si": 1.0}
        self.no_answer = False
        self.log = False

    # -- simulation -------------------------------------------------------
    def keyed(self):
        return bool(self.ptt_pin or self.cat_tx)

    def pa_in_line(self):
        return self.keyed() and self.pa == 1 and not (self.flags & TRIP_MASK)

    def tick(self):
        with self.lock:
            now = time.time()
            if self.cat_tx and now > self.cat_tx_until:
                self.cat_tx = 0
                print("[emu] CAT TX timeout, back to RX")
            if self.band_mode == 1 and not self.keyed():
                self.band = self.radio_band
            if self.tune_state == 2 and now >= self.tune_end:
                if self.load_swr > 3.0:
                    self.tune_state, self.tune_metric = 3, 900 + random.randint(0, 200)
                else:
                    self.tune_state, self.tune_metric = 1, int(150 + self.load_swr * 150)
                    self.atu_mem[self.band] = random.randint(0x010101, 0x7F7F7F)
                    self.atu = 1
                print("[emu] tune finished:", self.tune_state)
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
            swr_out = 1.0 if po == 0 else (1.1 if self.atu and self.tune_state == 1 else self.load_swr)
            for k, v in (("po", po), ("pi", pi), ("so", swr_out), ("si", 1.05 if pi else 1.0)):
                self.peak[k] = max(v, self.peak[k] * 0.8)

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
                if busy:
                    return "E3;"
                if self.drive >= 10:
                    self.tune_state = 4
                    return "TU4;"
                self.tune_state, self.tune_end = 2, time.time() + 3.0
                return "TU2;"
            if c == "TR" and p == "":
                return "TR%d,%d,%06X;" % (self.tune_state, self.tune_metric, self.atu_mem.get(self.band, 0))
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
            if c == "PT" and p == "":
                return "PT%d;" % self.keyed()
            if c == "RA" and p == "":
                return "RA" + ",".join(str(random.randint(0, 4095)) for _ in range(12)) + ";"
            if c == "RL" and p == "":
                return "RL%06X;" % (1 << min(self.band, 6))
            return "?;"


class Parser:
    def __init__(self, amp, write):
        self.amp, self.write, self.buf, self.overflow = amp, write, "", False

    def feed(self, data):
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
  fault <hex>     force fault flags (e.g. 2 = high SWR), 'fault 0' clears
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
                elif w[0] == "off":
                    amp.no_answer = True
                elif w[0] == "on":
                    amp.no_answer = False
                elif w[0] == "log":
                    amp.log = w[1] == "on"
                elif w[0] == "state":
                    print("band %s %s, PA %d (in line %d), ATU %d, keyed %d (CAT %d), tune %d, flags %04X, meters %s"
                          % (BANDS[amp.band], "AUTO" if amp.band_mode else "MANUAL", amp.pa, amp.pa_in_line(),
                             amp.atu, amp.keyed(), amp.cat_tx, amp.tune_state, amp.flags, amp.meters()))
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
    a = ap.parse_args()
    if not a.port and not a.pty:
        ap.error("give --port or --pty")

    amp = Amp()
    amp.log = a.log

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

    def ticker():
        while True:
            amp.tick()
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
