#!/usr/bin/env python3
"""Remote mode of the card's boot stage (src/boot, BOOT.BIN), over the
radio's USB serial port: update the programs on the card, look at the
screen, try code in RAM.

Start this first, then switch the radio on with the USB cable in: BOOT.BIN
waits a few seconds for the port to be opened, and stays in remote mode
when it is. Without a computer it starts APP.BIN.

    python3 tools/ic705_update.py APP.BIN --run           new APP.BIN, then start it
    python3 tools/ic705_update.py BOOT.BIN --boot         new BOOT.BIN, then restart
    python3 tools/ic705_update.py app.bin=APP.BIN         under another name
    python3 tools/ic705_update.py --ls                    the files in \\IC-705
    python3 tools/ic705_update.py --shot screen.png       what the LCD shows
    python3 tools/ic705_update.py --load t.bin@20600000 --go 20600000
                                                          code into RAM, call it
    python3 tools/ic705_update.py --cmd "md fcff770c 4"   any command, its answer

The port is found by its USB ID (1209:0001) unless --port names it; with
--port socket://127.0.0.1:4520 it talks to the emulator (ic705_emu.py --usb
4520). Needs pyserial (pip install pyserial).
"""
import argparse
import os
import random
import sys
import time
import struct
import zlib

import serial
import serial.tools.list_ports

VID, PID = 0x1209, 0x0001
PROMPT = b"ic705> "


def find_port(wait):
    end = time.time() + wait
    while True:
        for p in serial.tools.list_ports.comports():
            if p.vid == VID and p.pid == PID:
                return p.device
        if time.time() >= end:
            sys.exit("no IC-705 SD boot port (USB 1209:0001) found: switch the radio on "
                     "with the cable in while this waits (--wait)")
        time.sleep(0.1)


class Radio:
    def __init__(self, url):
        # a port that has just appeared may not open for a moment
        end = time.time() + 3
        while True:
            try:
                self.s = serial.serial_for_url(url, baudrate=115200, timeout=0.2)
                break
            except serial.SerialException:
                if time.time() >= end:
                    raise
                time.sleep(0.05)
        self.s.dtr = True               # what makes the boot stage talk
        self.buf = b""

    def until(self, *marks, timeout=5.0):
        """Read until one of @marks has arrived; returns all read up to and
        including it."""
        end = time.time() + timeout
        while True:
            for m in marks:
                i = self.buf.find(m)
                if i >= 0:
                    out, self.buf = self.buf[:i + len(m)], self.buf[i + len(m):]
                    return out
            if time.time() >= end:
                raise TimeoutError("no answer from the radio (got %r)" % self.buf[-200:])
            self.buf += self.s.read(256)

    def sync(self):
        """To an empty prompt, whatever was typed or printed before. The
        banner and prompt the radio prints when the port opens may come at
        any moment, so a prompt alone could be an old one: wait for the
        answer to an echo of something unique, then its prompt."""
        mark = b"SYNC%08X" % random.getrandbits(32)
        self.s.write(b"\x15echo " + mark + b"\r")   # Ctrl-U: half typed goes
        self.until(b"\n" + mark + b"\r\n")          # the answer, not the echo
        self.until(PROMPT)
        # no log lines as they come (the console's "log on"): one between a
        # command and its answer would end up in the answer
        self.s.write(b"log off\r")
        self.until(PROMPT)

    def command(self, line, timeout=5.0):
        self.s.write(line.encode() + b"\r")
        out = self.until(PROMPT, timeout=timeout)
        out = out[:-len(PROMPT)].decode(errors="replace").replace("\r", "")
        return out.split("\n", 1)[1] if "\n" in out else ""   # minus the echo

    def put(self, path, name):
        data = open(path, "rb").read()
        t = time.localtime(os.path.getmtime(path))
        date = (t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday
        tm = t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2
        crc = zlib.crc32(data) & 0xFFFFFFFF
        self.s.write(b"put %s %d %08x %x %x\r" % (name.encode(), len(data), crc, date, tm))
        out = self.until(b"ready\r\n", PROMPT).decode(errors="replace")
        if not out.endswith("ready\r\n"):
            sys.exit("%s: %s" % (name, out.split("\n", 1)[-1].strip()))
        start = time.time()
        for i in range(0, len(data), 4096):
            self.s.write(data[i:i + 4096])
        self.s.flush()
        out = self.until(PROMPT, timeout=30).decode(errors="replace").replace("\r", "")
        out = out[:-len(PROMPT)].strip()
        print("%s: %s (%.1f s)" % (name, out, time.time() - start))
        if not out.startswith("ok "):
            sys.exit(1)


def png(path, w, h, rgb565):
    """@rgb565 (little-endian, row by row) as an 8-bit RGB PNG."""
    rows = bytearray()
    px = struct.unpack("<%dH" % (w * h), rgb565)
    for y in range(h):
        rows.append(0)
        for v in px[y * w:(y + 1) * w]:
            r, g, b = v >> 11, v >> 5 & 63, v & 31
            rows += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n"
                + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
                + chunk(b"IEND", b""))


def shot(r, path):
    r.s.write(b"shot\r")
    r.until(b"\r\n")                    # the echo
    line = r.until(b"\r\n", PROMPT).decode(errors="replace").strip()
    f = line.split()
    if len(f) != 5 or f[0] != "shot" or f[3] != "RGB565":
        sys.exit("shot: %s" % line)
    w, h, n = int(f[1]), int(f[2]), int(f[4])
    start = time.time()
    while len(r.buf) < n:
        r.buf += r.s.read(n - len(r.buf))
        if time.time() - start > 30:
            sys.exit("shot: only %d of %d bytes" % (len(r.buf), n))
    data, r.buf = r.buf[:n], r.buf[n:]
    r.until(PROMPT)
    png(path, w, h, data)
    print("%s: %dx%d (%.1f s)" % (path, w, h, time.time() - start))


def load(r, spec):
    path, _, addr = spec.rpartition("@")
    if not path:
        sys.exit("--load wants FILE@ADDR (hex)")
    data = open(path, "rb").read()
    crc = zlib.crc32(data) & 0xFFFFFFFF
    r.s.write(b"load %s %d %08x\r" % (addr.encode(), len(data), crc))
    out = r.until(b"ready\r\n", PROMPT).decode(errors="replace")
    if not out.endswith("ready\r\n"):
        out = out.replace("\r", "").replace(PROMPT.decode(), "")
        sys.exit("load: %s" % out.split("\n", 1)[-1].strip())
    for i in range(0, len(data), 4096):
        r.s.write(data[i:i + 4096])
    r.s.flush()
    out = r.until(PROMPT, timeout=30).decode(errors="replace").replace("\r", "")
    out = out[:-len(PROMPT)].strip()
    print("%s: %s" % (path, out))
    if not out.startswith("ok "):
        sys.exit(1)


def last_words(r, cmd):
    """Send @cmd, after which the port goes away, and print what came back
    before it did."""
    r.s.timeout = 0.01                  # take each piece as it comes: on Windows
    r.s.write(cmd + b"\r")              # a read still waiting when the device goes
    try:                                # loses what it had
        r.until(PROMPT, timeout=3)      # "error: ...", then the prompt
    except (serial.SerialException, TimeoutError, OSError):
        pass                            # gone
    try:
        r.s.close()
    except (serial.SerialException, OSError):
        pass
    text = r.buf.decode(errors="replace").replace("\r", "")
    for line in text.split("\n")[1:]:   # minus the echo
        if line.strip() and line != PROMPT.decode():
            print(line.strip())


def gone(wait):
    """Until the radio's port has left the list."""
    end = time.time() + wait
    while time.time() < end and any(p.vid == VID and p.pid == PID
                                    for p in serial.tools.list_ports.comports()):
        time.sleep(0.1)


HUB = "http://127.0.0.1:" + os.environ.get("IC705_HUB_HTTP", "8766")


def hub_release(on):
    """If tools/ic705_hub.py is sharing the port, ask it to let go (@on) or
    take it back; True if a hub answered."""
    import json
    import urllib.request
    try:
        req = urllib.request.Request(HUB + "/api/release", data=json.dumps({"on": on}).encode(),
                                     headers={"Content-Type": "application/json"})
        urllib.request.urlopen(req, timeout=1).read()
    except OSError:
        return False
    if on:
        time.sleep(0.3)                 # its reader closes the port
    return True


def main():
    if hub_release(True):
        try:
            run()
        finally:
            hub_release(False)
    else:
        run()


def run():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("files", nargs="*", help="FILE or FILE=NAME (an 8.3 name in \\IC-705)")
    ap.add_argument("--port", help="serial port or pyserial URL; found by USB ID if not given")
    ap.add_argument("--wait", type=float, default=30, help="seconds to wait for the port")
    ap.add_argument("--ls", action="store_true", help="list \\IC-705")
    ap.add_argument("--run", action="store_true", help="hand the radio over to APP.BIN afterwards")
    ap.add_argument("--boot", action="store_true",
                    help="start BOOT.BIN again afterwards (stays in remote mode)")
    ap.add_argument("--shot", metavar="FILE.png", help="save what the LCD shows")
    ap.add_argument("--load", metavar="FILE@ADDR", action="append", default=[],
                    help="FILE into RAM at ADDR (hex), not to the card")
    ap.add_argument("--go", metavar="ADDR", help="call the code at ADDR (hex) and show what it returns")
    ap.add_argument("--cmd", metavar="LINE", action="append", default=[],
                    help="any command (md, mw, info, ...); its answer is printed")
    ap.add_argument("--timeout", type=float, default=10, help="seconds to wait for --go and --cmd")
    a = ap.parse_args()
    sys.stdout.reconfigure(errors="replace")    # whatever the radio sends
    r = Radio(a.port or find_port(a.wait))
    r.sync()
    for f in a.files:
        path, _, name = f.partition("=")
        r.put(path, (name or os.path.basename(path)).upper())
    for spec in a.load:
        load(r, spec)
    if a.ls:
        print(r.command("ls"), end="")
    for line in a.cmd:
        print(r.command(line, timeout=a.timeout), end="")
    if a.go:
        print(r.command("go " + a.go, timeout=a.timeout), end="")
    if a.shot:
        shot(r, a.shot)
    if a.run or a.boot:
        # "starting ...", then the port goes away (or "error: ...")
        start = time.time()
        last_words(r, b"run" if a.run else b"boot")
        if a.run or a.port:
            return
        gone(a.wait)
        find_port(a.wait)
        print("boot stage restarted, port back after %.1f s" % (time.time() - start))


if __name__ == "__main__":
    main()
