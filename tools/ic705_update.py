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

Over Wi-Fi, to APP.BIN's command line on TCP port 7050 (the radio's
address is on its WLAN Set page):

    python3 tools/ic705_update.py --host 192.168.1.50 APP.BIN --restart
    python3 tools/ic705_update.py --host 192.168.1.50 --shot screen.png

--restart starts the new APP.BIN at once, the network back some seconds
later; --run and --boot need the USB cable. --password (or the
environment's IC705_CONSOLE_PASSWORD) answers CONSOLE_PASSWORD in
WIFI.TXT.

The port is found by its USB ID (1209:0001) unless --port or --host names
it; with --port socket://127.0.0.1:4520 it talks to the emulator
(ic705_emu.py --usb 4520). Needs pyserial (pip install pyserial).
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
NET_PORT = 7050                         # APP.BIN's command line over Wi-Fi (src/wifi/netcon.c)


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

    def login(self, password):
        """The network console asks for its password first, if it has one."""
        if password is None:
            return
        self.until(b"password: ", timeout=5)
        self.s.write(password.encode() + b"\r")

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
            self.buf += self.s.read(max(256, self.s.in_waiting))     # all there is: a long log comes fast

    def sync(self):
        """To an empty prompt, whatever was typed or printed before. The
        banner and prompt the radio prints when the port opens may come at
        any moment, so a prompt alone could be an old one: wait for the
        answer to an echo of something unique, then its prompt."""
        # the log the radio prints when the port opens (long after a long
        # day): let it end, half a second quiet, before typing over it
        end, quiet = time.time() + 30, time.time() + 0.5
        while time.time() < min(end, quiet):
            got = self.s.read(max(256, self.s.in_waiting))
            if got:
                self.buf += got
                quiet = time.time() + 0.5
        mark = b"SYNC%08X" % random.getrandbits(32)
        self.s.write(b"\x15echo " + mark + b"\r")   # Ctrl-U: half typed goes
        try:
            # the answer, not the echo; the radio first prints the log kept
            # so far, which after a long day takes more than a few seconds
            self.until(b"\n" + mark + b"\r\n", timeout=20.0)
        except TimeoutError:
            if self.buf.rstrip().endswith(b"password:"):   # netcon's prompt, not a log line
                sys.exit("the radio wants its console password (--password)")
            raise
        self.until(PROMPT)
        # no log lines as they come (the console's "log on"): one between a
        # command and its answer would end up in the answer. Lines already
        # on their way end with a prompt of their own, which could be taken
        # for this one's (over the network the session's whole log comes
        # just as this starts): synced once more after it
        self.s.write(b"log off\r")
        mark = b"SYNC%08X" % random.getrandbits(32)
        self.s.write(b"echo " + mark + b"\r")
        self.until(b"\n" + mark + b"\r\n")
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
        # USB takes a MB in a few seconds; Wi-Fi may take longer
        out = self.until(PROMPT, timeout=30 + len(data) / 20000).decode(errors="replace")
        out = out.replace("\r", "")[:-len(PROMPT)].strip()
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
    before it did; True if it was refused ("error: ...", the radio
    transmitting for one: the program goes on as it was)."""
    r.s.timeout = 0.01                  # take each piece as it comes: on Windows
    r.s.write(cmd + b"\r")              # a read still waiting when the device goes
    said = b""                          # loses what it had
    try:
        said = r.until(PROMPT, timeout=3)   # "error: ...", then the prompt: refused
    except (serial.SerialException, TimeoutError, OSError):
        pass                            # gone
    try:
        r.s.close()
    except (serial.SerialException, OSError):
        pass
    text = (said + r.buf).decode(errors="replace").replace("\r", "")
    lines = [line.strip() for line in text.split("\n")[1:]     # minus the echo
             if line.strip() and line != PROMPT.decode()]
    for line in lines:
        print(line)
    return any(line.startswith("error:") for line in lines)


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
    a = args()
    # the hub shares the USB port; over the network nothing needs it
    if not a.port.startswith("socket://") and hub_release(True):
        try:
            run(a)
        finally:
            hub_release(False)
    else:
        run(a)


def args():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("files", nargs="*", help="FILE or FILE=NAME (an 8.3 name in \\IC-705)")
    ap.add_argument("--port", help="serial port or pyserial URL; found by USB ID if not given")
    ap.add_argument("--host", help="the radio's IP address: its command line over Wi-Fi, "
                    "TCP port %d" % NET_PORT)
    ap.add_argument("--password", default=os.environ.get("IC705_CONSOLE_PASSWORD"),
                    help="the network console's password, if WIFI.TXT sets one")
    ap.add_argument("--restart", action="store_true",
                    help="APP.BIN again from the card afterwards (USB or network)")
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
    if a.host:
        host = a.host if ":" in a.host else "%s:%d" % (a.host, NET_PORT)
        a.port = "socket://" + host
    if a.port and not a.port.startswith("socket://"):
        a.password = None               # USB asks for none
    a.port = a.port or ""
    return a


def run(a):
    sys.stdout.reconfigure(errors="replace")    # whatever the radio sends
    r = Radio(a.port or find_port(a.wait))
    if a.port.startswith("socket://") and a.password is not None:
        r.login(a.password)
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
    if a.restart:
        if last_words(r, b"restart"):   # "restarting: ...", then the link goes
            sys.exit(1)
        return
    if a.run or a.boot:
        # "starting ...", then the port goes away (or "error: ...")
        start = time.time()
        if last_words(r, b"run" if a.run else b"boot"):
            sys.exit(1)
        if a.run or a.port:
            return
        gone(a.wait)
        find_port(a.wait)
        print("boot stage restarted, port back after %.1f s" % (time.time() - start))


if __name__ == "__main__":
    main()
