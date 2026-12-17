#!/usr/bin/env python3
"""The radio's receive audio, over TCI (TCI=ON in WIFI.TXT), into a WAV
file; and its frequency, mode and S-meter.

    python3 tools/tci_rxcap.py --host IP                      what it is on
    python3 tools/tci_rxcap.py --host IP --freq 7074000 --mode usb
    python3 tools/tci_rxcap.py --host IP --seconds 30 rx.wav  30 s of audio

Receive only: it sends the audio stream's settings, audio_start and
audio_stop, and vfo and modulation if asked; never a command that would
transmit (the radio refuses those anyway).

The audio comes as int16 mono at --rate (48000 unless asked). The radio
numbers its audio frames (the header's word 8): when one is missing, the
radio left audio out to catch up, and the WAV gets silence of the same
length in its place, so what follows stays at its time. Each gap is
listed. Only the Python standard library.
"""
import argparse
import base64
import hashlib
import os
import socket
import struct
import sys
import time
import wave

GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class TCI:
    def __init__(self, host, port, timeout=5.0):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET / HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\n"
                        "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                        "Sec-WebSocket-Version: 13\r\n\r\n" % (host, port, key)).encode())
        self.buf = b""
        while b"\r\n\r\n" not in self.buf:
            self._recv()
            if len(self.buf) > 8192:
                raise RuntimeError("not a WebSocket answer")
        head, self.buf = self.buf.split(b"\r\n\r\n", 1)
        lines = head.decode("latin-1").split("\r\n")
        fields = dict((k.strip().lower(), v.strip())
                      for k, v in (l.split(":", 1) for l in lines[1:] if ":" in l))
        want = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
        if " 101 " not in lines[0] or fields.get("sec-websocket-accept") != want:
            raise RuntimeError("TCI upgrade refused: %r" % lines[0])
        self.values = {}                # the last of each message: "vfo" -> "0,0,7074000"
        self.errors = []

    def _recv(self):
        d = self.s.recv(65536)
        if not d:
            raise RuntimeError("the radio closed the connection")
        self.buf += d

    def _need(self, n):
        while len(self.buf) < n:
            self._recv()

    def send(self, text):
        data, mask = text.encode(), os.urandom(4)
        n = len(data)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0xFE]) + struct.pack(">H", n))
        self.s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def frame(self):
        """the next frame, (opcode, data); text is taken into values on the way"""
        self._need(2)
        op, n, h = self.buf[0] & 15, self.buf[1] & 127, 2
        if n == 126:
            self._need(4)
            n, h = struct.unpack(">H", self.buf[2:4])[0], 4
        elif n == 127:
            self._need(10)
            n, h = struct.unpack(">Q", self.buf[2:10])[0], 10
        self._need(h + n)
        data, self.buf = self.buf[h:h + n], self.buf[h + n:]
        if op == 9:                     # ping: pong, or the radio drops us
            self.s.sendall(bytes([0x8A, 0x80 | len(data)]) + b"\0\0\0\0" + data)
        elif op == 1:
            for msg in data.decode("latin-1").split(";"):
                name, _, args = msg.partition(":")
                if name.startswith("error"):
                    self.errors.append(msg)
                elif name:
                    self.values[name] = args
        elif op == 8:
            raise RuntimeError("the radio closed the connection")
        return op, data

    def until(self, test, seconds=3.0):
        end = time.time() + seconds
        while not test():
            if time.time() > end:
                raise RuntimeError("no answer from the radio")
            self.frame()


def show(t):
    v = t.values
    hz = v.get("vfo", "0,0,?").split(",")[-1]
    print("%s, %s Hz, %s%s" % (v.get("device", "?"), hz, v.get("modulation", "0,?").split(",")[-1],
                              (", S-meter %s dBm" % v["rx_smeter"].split(",")[-1]) if "rx_smeter" in v else ""))


def record(t, a):
    """a.seconds of audio into a.wav; returns the gaps, (sample offset, samples missing)"""
    for c in ("audio_samplerate:%d;" % a.rate, "audio_stream_sample_type:int16;",
              "audio_stream_channels:1;", "audio_stream_samples:%d;" % a.block, "audio_start:0;"):
        t.send(c)
    pcm, gaps, have, expected = [], [], 0, None
    total = int(a.seconds * a.rate)
    try:
        while have < total:
            op, d = t.frame()
            if op != 2 or len(d) < 64:
                continue
            rate, fmt, length, typ, ch, count = struct.unpack_from("<IIxxxxxxxxIIII", d, 4)
            if typ != 1 or fmt != 0 or ch != 1 or rate != a.rate or len(d) != 64 + 2 * length:
                continue                # from before our settings took
            if expected is not None and count != expected:
                missing = ((count - expected) & 0xFFFFFFFF) * length
                gaps.append((have, missing))
                pcm.append(bytes(2 * missing))
                have += missing
            expected = (count + 1) & 0xFFFFFFFF
            pcm.append(d[64:])
            have += length
    finally:
        try:
            t.send("audio_stop:0;")
        except OSError:
            pass
    data = b"".join(pcm)[:2 * total]
    with wave.open(a.wav, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(a.rate)
        w.writeframes(data)
    return gaps


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("wav", nargs="?", help="where the audio goes (with --seconds)")
    ap.add_argument("--host", required=True, help="the radio's address (its WLAN Set page)")
    ap.add_argument("--port", type=int, default=40001)
    ap.add_argument("--freq", type=int, help="tune here first, Hz")
    ap.add_argument("--mode", help="this mode first: lsb usb cw am nfm wfm")
    ap.add_argument("--seconds", type=float, help="record this long")
    ap.add_argument("--rate", type=int, default=48000, choices=(8000, 12000, 24000, 48000))
    ap.add_argument("--block", type=int, default=480, help="samples per TCI frame, 100..2048")
    a = ap.parse_args()
    if bool(a.seconds) != bool(a.wav):
        ap.error("--seconds and a WAV file go together")

    t = TCI(a.host, a.port)
    t.until(lambda: "ready" in t.values)
    if t.values.get("receive_only") != "true":
        sys.exit("tci_rxcap: the radio did not say receive_only:true; not going on")
    if a.mode:
        t.send("modulation:0,%s;" % a.mode.lower())
    if a.freq:
        t.send("vfo:0,0,%d;" % a.freq)
    # The radio answers in order, and nothing but a request brings
    # audio_stream_channels: its answer means those before it are in.
    # (rx_smeter could not say so: the radio sends it by itself too.)
    t.values.pop("audio_stream_channels", None)
    t.send("audio_stream_channels:1;")
    t.until(lambda: "audio_stream_channels" in t.values)
    t.values.pop("rx_smeter", None)
    t.send("rx_smeter:0,0;")
    try:                                # no reading before the receiver is up: none comes
        t.until(lambda: "rx_smeter" in t.values, 1.0)
    except RuntimeError:
        pass
    show(t)
    if a.seconds:
        gaps = record(t, a)
        print("%s: %.1f s at %d Hz" % (a.wav, a.seconds, a.rate))
        for at, n in gaps:
            print("  gap at %.3f s: %d samples (%.1f ms) left out by the radio"
                  % (at / a.rate, n, 1000.0 * n / a.rate))
    t.s.close()
    for e in t.errors:
        print("the radio refused: %s" % e, file=sys.stderr)
    sys.exit(1 if t.errors else 0)


if __name__ == "__main__":
    main()
