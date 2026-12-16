#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Simulated radio for testing the bridge's radio links without a real radio.

One simulated transceiver (frequency, TX state, mode) is served in every
protocol the bridge can follow, all at the same time:

  rigctld   Hamlib rigctld (TCP)             --rigctld 4532
  flex      FlexRadio SmartSDR API (TCP)     --flex 4992
  tci       TCI over WebSocket (TCP)         --tci 40001
  kenwood   Kenwood/Elecraft ASCII (TCP)     --kenwood 4600
  yaesu     newer Yaesu ASCII (TCP)          --yaesu 4601
  civ       Icom CI-V (TCP)                  --civ 4602   (address --civ-addr, default 94)
  ft817     Yaesu FT-817 binary (TCP)        --ft817 4603
  n1mm      N1MM RadioInfo UDP               --n1mm 192.168.1.255:12060
  serial    one of kenwood/yaesu/civ/ft817 on a real serial port (needs pyserial):
            --serial /dev/ttyUSB0 --serial-dialect civ --baud 19200

Connect a USB serial adapter to the bridge's radio UART (3.3 V TTL) to test the
serial dialects. Commands on stdin:

  f <freq>     set the frequency (Hz, kHz or MHz: 14074000, 14074, 14.074)
  tx / rx      transmit / receive
  m <mode>     mode (USB, LSB, CW, FM, AM, DIGU ...)
  sweep        step through all bands, 2 s each, with a short TX on each
  status       show the state
  quit

--script "7.074;tx;rx;14.074" runs commands one per --step seconds (for tests).
"""
import argparse
import asyncio
import base64
import hashlib
import struct
import sys
import time


class Radio:
    def __init__(self):
        self.freq = 14074000
        self.tx = False
        self.mode = "USB"
        self.listeners = []

    def changed(self):
        for cb in list(self.listeners):
            try:
                cb()
            except Exception as e:  # a closed client
                print("listener:", e)

    def set_freq(self, hz):
        self.freq = int(hz)
        self.changed()

    def set_tx(self, on):
        self.tx = on
        self.changed()


radio = Radio()


def parse_freq(s):
    v = float(s)
    if v < 1000:
        return int(round(v * 1e6))
    if v < 1e6:
        return int(round(v * 1e3))
    return int(v)


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


# ---------------------------------------------------------------------------
# rigctld

async def rigctld(reader, writer):
    log("rigctld: client", writer.get_extra_info("peername"))
    try:
        while True:
            line = await reader.readline()
            if not line:
                break
            c = line.decode(errors="replace").strip()
            if c in ("f", "\\get_freq"):
                writer.write(b"%d\n" % radio.freq)
            elif c in ("t", "\\get_ptt"):
                writer.write(b"%d\n" % (1 if radio.tx else 0))
            elif c in ("m", "\\get_mode"):
                writer.write(("%s\n2400\n" % radio.mode).encode())
            elif c == "q":
                break
            else:
                writer.write(b"RPRT -11\n")
            await writer.drain()
    except ConnectionError:
        pass
    writer.close()


# ---------------------------------------------------------------------------
# FlexRadio SmartSDR API

async def flex(reader, writer):
    log("flex: client", writer.get_extra_info("peername"))
    handle = "4F3A2B1C"
    subscribed = set()

    def status():
        if "slice" in subscribed:
            writer.write(("S%s|slice 0 in_use=1 RF_frequency=%.6f tx=0 mode=USB\n" % (handle, 7.2)).encode())
            writer.write(("S%s|slice 1 in_use=1 RF_frequency=%.6f tx=1 mode=%s\n" %
                          (handle, radio.freq / 1e6, radio.mode)).encode())
        if "tx" in subscribed:
            writer.write(("S0|interlock tx_client_handle=0x%s state=%s source=SW tx_allowed=1 amplifier=\n" %
                          (handle, "TRANSMITTING" if radio.tx else "READY")).encode())

    radio.listeners.append(status)
    writer.write(("V1.4.0.0\nH%s\n" % handle).encode())
    try:
        while True:
            line = await reader.readline()
            if not line:
                break
            l = line.decode(errors="replace").strip()
            if not l.startswith("C"):
                continue
            seq, _, cmd = l[1:].partition("|")
            if cmd.startswith("sub "):
                subscribed.add(cmd.split()[1])
            writer.write(("R%s|0|\n" % seq).encode())
            if cmd.startswith("sub "):
                status()
            await writer.drain()
    except ConnectionError:
        pass
    radio.listeners.remove(status)
    writer.close()


# ---------------------------------------------------------------------------
# TCI (WebSocket)

def ws_frame(text):
    p = text.encode()
    if len(p) < 126:
        return bytes([0x81, len(p)]) + p
    return bytes([0x81, 126]) + struct.pack(">H", len(p)) + p


async def tci(reader, writer):
    log("tci: client", writer.get_extra_info("peername"))
    req = await reader.readuntil(b"\r\n\r\n")
    key = ""
    for l in req.decode(errors="replace").split("\r\n"):
        if l.lower().startswith("sec-websocket-key:"):
            key = l.split(":", 1)[1].strip()
    acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
    writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  "Sec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())

    def status():
        writer.write(ws_frame("vfo:0,0,%d;modulation:0,%s;trx:0,%s;" %
                              (radio.freq, radio.mode.lower(), "true" if radio.tx else "false")))

    writer.write(ws_frame("protocol:ExpertSDR3,1.9;device:SunSDR2PRO;receive_only:false;trx_count:2;"))
    writer.write(ws_frame("vfo:1,0,3573000;"))
    status()
    writer.write(ws_frame("ready;"))
    radio.listeners.append(status)
    try:
        while True:
            h = await reader.readexactly(2)
            n = h[1] & 0x7F
            if n == 126:
                n = struct.unpack(">H", await reader.readexactly(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", await reader.readexactly(8))[0]
            mask = await reader.readexactly(4) if h[1] & 0x80 else b"\0\0\0\0"
            p = bytes(b ^ mask[i & 3] for i, b in enumerate(await reader.readexactly(n)))
            if h[0] & 0x0F == 8:
                break
            if h[0] & 0x0F == 9:  # ping -> pong
                writer.write(bytes([0x8A, len(p)]) + p)
            if h[0] & 0x0F == 1:
                log("tci: got", p.decode(errors="replace"))
    except (asyncio.IncompleteReadError, ConnectionError):
        pass
    radio.listeners.remove(status)
    writer.close()


# ---------------------------------------------------------------------------
# Kenwood / Yaesu ASCII

def ascii_answer(cmd, yaesu):
    c = cmd.upper()
    if c == "FA" or (c == "FB"):
        return ("%s%09d;" if yaesu else "%s%011d;") % (c, radio.freq)
    if c == "FT":
        return "FT0;"
    if c == "IF":
        if yaesu:
            return "IF001%09d+000000200000;" % radio.freq
        # IF + 11 digit freq + 5 step + 5 RIT + rit xit 0 + 00 mem + TX/RX + mode ...
        return "IF%011d     +000000000%d20000000;" % (radio.freq, 1 if radio.tx else 0)
    if c == "TX" and yaesu:
        return "TX%d;" % (2 if radio.tx else 0)
    if c == "ID":
        return "ID0670;" if yaesu else "ID023;"
    return "?;"


def ascii_server(yaesu):
    async def serve(reader, writer):
        log("yaesu" if yaesu else "kenwood", ": client", writer.get_extra_info("peername"))
        buf = b""
        try:
            while True:
                d = await reader.read(256)
                if not d:
                    break
                buf += d
                while b";" in buf:
                    cmd, buf = buf.split(b";", 1)
                    writer.write(ascii_answer(cmd.decode(errors="replace").strip(), yaesu).encode())
                await writer.drain()
        except ConnectionError:
            pass
        writer.close()
    return serve


# ---------------------------------------------------------------------------
# CI-V

def civ_bcd(hz):
    out = []
    for _ in range(5):
        two = hz % 100
        out.append((two // 10) << 4 | (two % 10))
        hz //= 100
    return bytes(out)


class CivRadio:
    def __init__(self, addr, write):
        self.addr = addr
        self.write = write
        self.buf = b""

    def broadcast(self):
        self.write(bytes([0xFE, 0xFE, 0x00, self.addr, 0x00]) + civ_bcd(radio.freq) + b"\xFD")

    def feed(self, d):
        self.buf += d
        while b"\xFD" in self.buf:
            f, self.buf = self.buf.split(b"\xFD", 1)
            i = f.find(b"\xFE\xFE")
            if i < 0:
                continue
            f = f[i:]
            if len(f) < 5 or f[2] != self.addr:
                continue
            ctrl, cmd, data = f[3], f[4], f[5:]
            self.write(f + b"\xFD")  # the bus echoes every frame
            if cmd == 0x03:
                self.write(bytes([0xFE, 0xFE, ctrl, self.addr, 0x03]) + civ_bcd(radio.freq) + b"\xFD")
            elif cmd == 0x1C and data[:1] == b"\x00" and len(data) == 1:
                self.write(bytes([0xFE, 0xFE, ctrl, self.addr, 0x1C, 0x00, 1 if radio.tx else 0, 0xFD]))
            else:
                self.write(bytes([0xFE, 0xFE, ctrl, self.addr, 0xFA, 0xFD]))


def civ_server(addr):
    async def serve(reader, writer):
        log("civ: client", writer.get_extra_info("peername"))
        r = CivRadio(addr, writer.write)
        radio.listeners.append(r.broadcast)
        try:
            while True:
                d = await reader.read(256)
                if not d:
                    break
                r.feed(d)
                await writer.drain()
        except ConnectionError:
            pass
        radio.listeners.remove(r.broadcast)
        writer.close()
    return serve


# ---------------------------------------------------------------------------
# FT-817

class Ft817Radio:
    MODES = {"LSB": 0, "USB": 1, "CW": 2, "CWR": 3, "AM": 4, "FM": 8, "DIG": 10, "PKT": 12}

    def __init__(self, write):
        self.write = write
        self.buf = b""

    def feed(self, d):
        self.buf += d
        while len(self.buf) >= 5:
            c, self.buf = self.buf[:5], self.buf[5:]
            if c[4] == 0x03:
                s = "%08d" % (radio.freq // 10)
                self.write(bytes(int(s[i:i + 2], 16) for i in range(0, 8, 2)) +
                           bytes([self.MODES.get(radio.mode.upper(), 1)]))
            elif c[4] == 0xF7:
                self.write(bytes([0x05 if radio.tx else 0xFF]))


async def ft817(reader, writer):
    log("ft817: client", writer.get_extra_info("peername"))
    r = Ft817Radio(writer.write)
    try:
        while True:
            d = await reader.read(64)
            if not d:
                break
            r.feed(d)
            await writer.drain()
    except ConnectionError:
        pass
    writer.close()


# ---------------------------------------------------------------------------
# N1MM RadioInfo (UDP)

def n1mm_xml():
    f = radio.freq // 10
    return ('<?xml version="1.0" encoding="utf-8"?>\r\n<RadioInfo>\r\n  <app>N1MM</app>\r\n'
            '  <StationName>SIM</StationName>\r\n  <RadioNr>1</RadioNr>\r\n  <Freq>%d</Freq>\r\n'
            '  <TXFreq>%d</TXFreq>\r\n  <Mode>%s</Mode>\r\n  <IsTransmitting>%s</IsTransmitting>\r\n'
            '</RadioInfo>' % (f, f, radio.mode, "True" if radio.tx else "False")).encode()


async def n1mm(target):
    host, port = target.rsplit(":", 1)
    loop = asyncio.get_running_loop()
    import socket
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    send = lambda: s.sendto(n1mm_xml(), (host, int(port)))
    radio.listeners.append(send)
    log("n1mm: sending RadioInfo to", target)
    while True:
        send()
        await asyncio.sleep(5)


# ---------------------------------------------------------------------------

def command(line):
    p = line.split()
    if not p:
        return True
    c = p[0].lower()
    if c in ("q", "quit", "exit"):
        return False
    if c == "f" and len(p) > 1:
        radio.set_freq(parse_freq(p[1]))
    elif c == "tx":
        radio.set_tx(True)
    elif c == "rx":
        radio.set_tx(False)
    elif c == "m" and len(p) > 1:
        radio.mode = p[1].upper()
        radio.changed()
    elif c == "sweep":
        asyncio.ensure_future(sweep())
    elif c == "status":
        pass
    else:
        try:
            radio.set_freq(parse_freq(c))
        except ValueError:
            print("commands: f <freq>, tx, rx, m <mode>, sweep, status, quit")
            return True
    log("radio: %.6f MHz %s %s" % (radio.freq / 1e6, radio.mode, "TX" if radio.tx else "RX"))
    return True


async def sweep():
    for f in (1840000, 3573000, 5357000, 7074000, 10136000, 14074000, 18100000, 21074000, 24915000,
              28074000, 50313000):
        command("f %d" % f)
        await asyncio.sleep(1.5)
        command("tx")
        await asyncio.sleep(0.5)
        command("rx")


async def stdin_loop():
    loop = asyncio.get_running_loop()
    while True:
        line = await loop.run_in_executor(None, sys.stdin.readline)
        if not line or not command(line.strip()):
            break


async def script_loop(script, step):
    for c in script.split(";"):
        await asyncio.sleep(step)
        command(c.strip())
    await asyncio.sleep(step)


async def serial_loop(dev, dialect, baud, addr):
    import serial  # pyserial
    s = serial.Serial(dev, baud, stopbits=2 if dialect == "ft817" else 1, timeout=0)
    log("serial: %s on %s at %d baud" % (dialect, dev, baud))
    if dialect == "civ":
        r = CivRadio(addr, s.write)
        radio.listeners.append(r.broadcast)
    elif dialect == "ft817":
        r = Ft817Radio(s.write)
    else:
        yaesu = dialect == "yaesu"
        buf = [b""]

        class R:
            def feed(self, d):
                buf[0] += d
                while b";" in buf[0]:
                    cmd, buf[0] = buf[0].split(b";", 1)
                    s.write(ascii_answer(cmd.decode(errors="replace").strip(), yaesu).encode())
        r = R()
    while True:
        d = s.read(256)
        if d:
            r.feed(d)
        await asyncio.sleep(0.005)


async def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rigctld", type=int)
    ap.add_argument("--flex", type=int)
    ap.add_argument("--tci", type=int)
    ap.add_argument("--kenwood", type=int)
    ap.add_argument("--yaesu", type=int)
    ap.add_argument("--civ", type=int)
    ap.add_argument("--civ-addr", default="94")
    ap.add_argument("--ft817", type=int)
    ap.add_argument("--n1mm", metavar="HOST:PORT")
    ap.add_argument("--serial")
    ap.add_argument("--serial-dialect", choices=["kenwood", "yaesu", "civ", "ft817"], default="civ")
    ap.add_argument("--baud", type=int, default=19200)
    ap.add_argument("--all", action="store_true", help="all TCP servers on their default ports "
                    "(4532 4992 40001, 4600-4603)")
    ap.add_argument("--script")
    ap.add_argument("--step", type=float, default=1.0)
    a = ap.parse_args()
    if a.all:
        a.rigctld = a.rigctld or 4532
        a.flex = a.flex or 4992
        a.tci = a.tci or 40001
        a.kenwood = a.kenwood or 4600
        a.yaesu = a.yaesu or 4601
        a.civ = a.civ or 4602
        a.ft817 = a.ft817 or 4603
    addr = int(a.civ_addr, 16)
    servers = []
    for port, handler, name in ((a.rigctld, rigctld, "rigctld"), (a.flex, flex, "flex"), (a.tci, tci, "tci"),
                                (a.kenwood, ascii_server(False), "kenwood"), (a.yaesu, ascii_server(True), "yaesu"),
                                (a.civ, civ_server(addr), "civ"), (a.ft817, ft817, "ft817")):
        if port:
            servers.append(await asyncio.start_server(handler, "0.0.0.0", port))
            log("%s on TCP port %d" % (name, port))
    tasks = []
    if a.n1mm:
        tasks.append(asyncio.ensure_future(n1mm(a.n1mm)))
    if a.serial:
        tasks.append(asyncio.ensure_future(serial_loop(a.serial, a.serial_dialect, a.baud, addr)))
    if not servers and not tasks:
        ap.error("nothing to serve: give at least one of --rigctld --flex --tci --kenwood --yaesu --civ "
                 "--ft817 --n1mm --serial or --all")
    command("status")
    if a.script:
        await script_loop(a.script, a.step)
    else:
        await stdin_loop()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
