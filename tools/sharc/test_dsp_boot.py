#!/usr/bin/env python3
"""Boot our own DSPPROG.BIN in the upstream SHARC simulator, the way the
ARM feeds it, and check what it does.

    python tools/sharc/test_dsp_boot.py src/build/dsp/DSPPROG.BIN src/build/dsp/dsp.dump

Both are built by tools/sharc/build_dsp.py; dsp.dump gives the addresses
of the program's variables frames, twi_err and af_word.

- the boot ROM: the first 384 words to NW 0x92000, run from 0x8C004 (and
  RTI at 0x8C030, the SPI interrupt's vector, which ends the ROM's load);
- the SPI's receive DMA (IISPI 0x1080, CSPI 0x1082, SPIDMAC 0x1084): a
  CSPI write takes that many words of the stream at once;
- FLAGS: P7_7 (FLAG1) must go low, then high; P7_6 (FLAG2) must end low;
- the ARM's command words on SPIB: an AF gain word 50 80 80 80 sent once
  it runs; the speaker (SPORT2B) must then be the USB audio (SPORT1A)
  times 4 (0x80 / 255)^2;
- the codec writes on the TWI, and the SPORTs: a made-up demodulated signal
  on SPORT4B must reach the codecs (SPORT1A, SPORT2B) without its DC, with
  the 1 kHz tone at the level the de-emphasis gives and the 19 kHz pilot
  gone (the 15 kHz low-pass); SPORT4A must reach SPORT6A unchanged;
  SPORT6B's slot 0 must be 0;
- the band scope: SPORT3A brings the FPGA's blocks (a marker frame, 1024
  frames of a complex tone at +200 kHz, idle frames), the ARM's span words
  for 1000 kHz (tag 0xA) come with the AF word; SPORT6B's slot 1 must
  then carry a sweep: 36 header words with that tag, 238 data words with
  the tone's peak at screen bin (200 + 500) / 1000 * 475.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import upstream_sim           # noqa: E402
upstream_sim.tools()          # the simulator, fetched the first time
import sharc_sim as S        # noqa: E402
import numpy as np           # noqa: E402

MR80 = (1 << 80) - 1
_f2u = S.f2u


def f2u(f):
    """The upstream f2u, with overflow giving +-infinity as on the SHARC
    (the upstream one raises, for results beyond float range)."""
    try:
        return _f2u(f)
    except OverflowError:
        return 0xFF800000 if f < 0 else 0x7F800000


S.f2u = f2u


class Sharc(S.Sharc):
    """The upstream simulator plus the multiplier register transfers
    (MR0F = Rk, Rk = MR1B, ...), which g21k uses at -O2 and the upstream
    simulator takes for a multifunction compute: compute bits 22..17 =
    100000, bit 16 T (1: to the MR register), bits 15..12 the register
    (0..2 MR0F..MR2F, 4..6 MR0B..MR2B), bits 11..8 Rk. MR0/MR1 are bits
    31..0 / 63..32 of the 80-bit result, MR2 bits 79..64 (sign-extended
    when read)."""

    def compute(self, c):
        if c >> 17 != 0b100000:
            return super().compute(c)
        to_mr, ai, k = c >> 16 & 1, c >> 12 & 0xF, c >> 8 & 0xF
        if ai & 3 == 3:
            raise NotImplementedError(f'MR transfer {c:#08x}')
        acc = self.MRB if ai & 4 else self.MRF
        sh = 32 * (ai & 3)
        width = 16 if ai & 3 == 2 else 32
        mask = ((1 << width) - 1) << sh
        if to_mr:
            v = self.R[k] & ((1 << width) - 1)
            acc = (acc & ~mask | v << sh) & MR80
            if ai & 4:
                self.MRB = acc
            else:
                self.MRF = acc
        else:
            v = (acc & mask) >> sh
            if width == 16:
                v = S.s32(v << 16) >> 16 & 0xFFFFFFFF
            self.R[k] = v

FRAMES = 3072                                   # audio frames to run
DC, TONE, PILOT, GAIN = -0.08, 0.3, 0.05, 0.5   # the test signal; wfm.c's gain


def deemph(hz, a=0.2425):
    z = np.exp(-2j * np.pi * hz / 48000)
    return a / (1 - (1 - a) * z)


# wfm.c's 15 kHz low-pass: the same scipy design, its coefficients printed
# with 10 digits as in wfm.c, so they round to the same floats
from scipy import signal as _signal                     # noqa: E402
LP = [[float('%.9e' % c) for c in (s[0], s[1], s[2], s[4], s[5])]
      for s in _signal.ellip(6, 0.1, 60, 15000 / 24000, output='sos')]


def lowpass(hz):
    w, h = _signal.sosfreqz([[b0, b1, b2, 1, a1, a2] for b0, b1, b2, a1, a2 in LP],
                            worN=[hz], fs=48000)
    return h[0]


SCOPE_TONE_KHZ = 200            # the scope test tone's offset, at 1000 kHz across
SPAN_WORDS = (0x3093E804, 0x31012401, 0x30A3E800)  # 1000 kHz, tag 0xA (stock)
# RF gain words and the attenuator bytes the stock program sends for them
# (0x00 at the start, for the most gain); 0x40 also puts the 30 dB pad in
RF_WORDS = (0x2300C003, 0x23004003)
RF_BYTES = [0x00, 0x1E, 0x20]


def source(x, ch, k, peek=False):
    """Word k of a receive channel: SPORT4B slot 0 the demodulated signal
    (DC, a 1 kHz tone, the 19 kHz pilot), slot 1 small; SPORT4A a ramp."""
    if (x, ch) == (4, 'B'):
        n, slot = divmod(k, 2)
        t = n / 48000
        v = (DC + TONE * np.sin(2 * np.pi * 1000 * t) + PILOT * np.sin(2 * np.pi * 19000 * t)
             if slot == 0 else 0.001)
        return int(round(v * 2 ** 31)) & 0xFFFFFF00
    if (x, ch) == (3, 'A'):             # the FPGA's scope blocks (scope.c)
        n, slot = divmod(k, 2)
        p = n % 1600
        if p == 0:
            return 0x7FFFFF00
        if p > 1024:
            return 0x80000000
        ph = 2 * np.pi * SCOPE_TONE_KHZ / 1536 * p      # 1536 kHz: f = 1
        v = 0.01 * (np.cos(ph) if slot == 0 else np.sin(ph))
        return int(round(v * 2 ** 31)) & 0xFFFFFF00
    return (0x0A000000 if ch == 'A' else 0x0E000000) + k


def expected(n):
    """wfm.c's filters, in float32 like the SHARC: DC blocker, de-emphasis,
    the low-pass's biquads, gain, for input frames 0..n-1."""
    f32 = np.float32
    x1 = h = y = f32(0)
    lp = [[f32(c) for c in bq] for bq in LP]
    s1 = [f32(0)] * len(lp)
    s2 = [f32(0)] * len(lp)
    out = []
    for k in range(n):
        x = f32(S.s32(source(4, 'B', 2 * k)) / 2 ** 31)
        h = f32(f32(x - x1) + f32(h * f32(0.999)))
        x1 = x
        y = f32(y + f32(f32(h - y) * f32(0.2425)))
        v = y
        for k, (b0, b1, b2, a1, a2) in enumerate(lp):
            o = f32(f32(b0 * v) + s1[k])
            s1[k] = f32(f32(f32(b1 * v) - f32(a1 * o)) + s2[k])
            s2[k] = f32(f32(b2 * v) - f32(a2 * o))
            v = o
        v = float(f32(v * f32(GAIN)))
        out.append(max(-1.0, min(v, 1 - 2 ** -31)))
    return np.array(out)


class FrameDma:
    """The SPORTs' chained DMA, a frame at a time (two words a channel every
    PERIOD steps; at 200 MHz a 48 kHz frame is about 4000 cycles), so the
    index registers move as on the chip: main.c follows SPORT4B's."""
    # 2000 steps a frame: the SHARC runs at about 246 MHz (PLL 20 x 12.288
    # MHz), 5100 cycles a 48 kHz frame; 600 was too few for the band
    # scope's slice of work each frame
    PERIOD = 2000

    def __init__(self, source, sink):
        self.source, self.sink = source, sink
        self.n = 0
        self.live = set()
        self.count = {}

    def tick(self, sim):
        self.n += 1
        if self.n < self.PERIOD:
            return
        self.n = 0
        R = sim.iop_regs
        for x in (1, 2, 3, 4, 6):
            base = S.Sports.BASE[x]
            ctl = R.get(base + (x & 1), 0)
            for ch, en, den, chen in (('A', 0, 18, 19), ('B', 24, 20, 21)):
                d = base + 0x40 + 8 * (x & 1) + (4 if ch == 'B' else 0)
                if not (ctl >> en & 1 and ctl >> den & 1 and ctl >> chen & 1):
                    self.live.discard((x, ch))
                    continue
                if (x, ch) not in self.live:
                    self.load(sim, d, R.get(d + 3, 0))
                    self.live.add((x, ch))
                for _ in range(2):
                    a = 0x80000 + (R[d] & 0x7FFFF)
                    if ctl >> 25 & 1:
                        self.sink(x, ch, sim.rd(a))
                    else:
                        k = self.count.get((x, ch), 0)
                        self.count[(x, ch)] = k + 1
                        sim.wr(a, self.source(x, ch, k))
                    R[d] = (R[d] + S.s32(R[d + 1])) & 0xFFFFFFFF
                    R[d + 2] -= 1
                    if R[d + 2] == 0:
                        self.load(sim, d, R[d + 3])

    @staticmethod
    def load(sim, d, link):
        p = 0x80000 + (link & 0x7FFFF)
        R = sim.iop_regs
        R[d], R[d + 1], R[d + 2], R[d + 3] = (sim.rd(p), sim.rd(p - 1), sim.rd(p - 2),
                                              sim.rd(p - 3))

REV = bytes(int(f'{b:08b}'[::-1], 2) for b in range(256))


class SpiDma:
    """The SPI port: first slave, receive DMA only, words from the stream;
    then (rf.c) master: the bytes written to TXSPI go to .tx, and SPISTAT
    says each is done at once."""
    def __init__(self, words):
        self.words, self.pos = words, 384
        self.r = {}
        self.tx = []

    def rd(self, sim, a):
        if a == 0x1002:
            return 0x01                         # SPIF, TXS clear
        return 0 if a == 0x1084 else self.r.get(a, 0)

    def wr(self, sim, a, v):
        self.r[a] = v
        if a == 0x1003:
            self.tx.append(v & 0xFF)
        if a == 0x1082:
            dst, step = self.r.get(0x1080, 0), S.s32(self.r.get(0x1081, 1))
            for k in range(v):
                w = self.words[self.pos] if self.pos < len(self.words) else 0xFFFFFFFF
                self.pos += 1
                sim.p_set(2 * (dst + k * step), w & 0xFFFF)
                sim.p_set(2 * (dst + k * step) + 1, w >> 16)


def main():
    syms = {f[2]: int(f[0], 16) for f in (l.split() for l in open(sys.argv[2]))
            if len(f) == 3 and f[1] == 's'}
    frames_at, twi_err_at = syms['_frames'], syms['_twi_err']
    raw = bytes(REV[b] for b in open(sys.argv[1], 'rb').read())
    words = [int.from_bytes(raw[i:i + 4], 'little') for i in range(0, len(raw), 4)]
    sim = Sharc()
    for k, w in enumerate(words[:384]):                 # the boot ROM
        sim.p_set(2 * (0x92000 + k), w & 0xFFFF)
        sim.p_set(2 * (0x92000 + k) + 1, w >> 16)
    sim.goto(0x8C004)
    spi = SpiDma(words)
    sim.iop[0x1000] = spi
    twi = S.Twi()
    sim.iop[0x4400] = twi
    sim.iop[0x1C32] = S.Dpi()
    spib = S.SpibLink()
    sim.iop[0x2800] = spib
    af = 0x80                                   # the AF gain word's value
    af_sent = None
    got = {}
    dma = FrameDma(source, lambda x, ch, w: got.setdefault((x, ch), []).append(w))
    sim.tickers.append(dma)

    flags = []
    for _ in range(40000000):            # the C build sets up more slowly
        sim.step()
        f = sim.sreg['FLAGS']
        if not flags or flags[-1][1] != f:
            flags.append((sim.cycles, f))
        # running (512 words out on SPORT2B): send the AF word, a byte
        # every 60 steps, and note how many SPORT2B words had gone out
        if af_sent is None and len(got.get((2, 'B'), [])) >= 512:
            for w in (0x50808000 | af,) + SPAN_WORDS + RF_WORDS:
                for k in (24, 16, 8, 0):
                    spib.xfer(sim, w >> k & 0xFF)
                    for _ in range(60):
                        sim.step()
                for _ in range(1500):   # the ARM's gap between words
                    sim.step()
            af_sent = len(got.get((2, 'B'), []))
        if len(got.get((1, 'A'), [])) >= 2 * FRAMES:
            break

    ok = True

    def check(cond, what):
        nonlocal ok
        print(('ok   ' if cond else 'FAIL ') + what)
        ok &= bool(cond)

    print('stream words read:', spi.pos, 'of', len(words))
    # the boot ROM idles until the SPI interrupt, whose vector is in the
    # kernel it has just loaded: it must be RTI
    check(sim.rd48(0x8C030) == 0x0B3E00000000, 'RTI at the SPI vector, 0x8C030')
    print('FLAGS:', ' '.join(f'{c}:{f:#x}' for c, f in flags))
    p77 = [f >> 2 & 1 for c, f in flags if f >> 3 & 1]
    check(0 in p77 and p77[-1] == 1 and p77.index(0) < len(p77) - 1,
          'P7_7 (FLAG1) low, then high')
    check(flags[-1][1] >> 4 & 3 == 2, 'P7_6 (FLAG2) an output, low')
    check(flags[-1][1] >> 26 & 1 == 1, 'FLAG13 high (the speaker amplifier)')
    regs = [twi.log[i + 1][2] for i in range(len(twi.log) - 2)
            if twi.log[i][1] == 'S']
    print('codec writes:', len(twi.log), 'log entries;', ' '.join(f'{r:02x}' for r in regs))
    # 15 to the USB codec, 21 to the speaker codec and 5 for its speaker
    # outputs
    check(len(regs) == 41, f'codec register writes: {len(regs)} of 41')
    check(sim.rd(twi_err_at) == 0, 'no codec time-outs (twi_err)')
    print('audio frames done:', sim.rd(frames_at))
    check(spi.tx == RF_BYTES, 'RF gain: attenuator bytes ' + ' '.join(f'{b:02x}' for b in spi.tx))
    le = sum(1 for (_, a), (_, b) in zip(flags, flags[1:]) if not a >> 18 & 1 and b >> 18 & 1)
    check(le == len(RF_BYTES), f'RF gain: {le} latch pulses on FLAG9')
    check(flags[-1][1] >> 20 & 1 == 1 and flags[-1][1] >> 10 & 1 == 0,
          'RF gain: the 30 dB pad in (FLAG10 high, FLAG5 low)')
    check(sim.rd(syms['_af_word']) == 0x50808000 | af,
          f'AF word received: {sim.rd(syms["_af_word"]):08x}')
    for x, ch in ((1, 'A'), (2, 'B')):
        out = got.get((x, ch), [])
        g = 4 * (af / 255) ** 2 if x == 2 else 1.0     # main.c: SPK_MAX 4
        check(len(out) >= 2 * FRAMES, f'SPORT{x}{ch}: {len(out)} words to the codec')
        left = np.array([S.s32(w) for w in out[0::2]], float) / 2 ** 31
        right = np.array([S.s32(w) for w in out[1::2]], float) / 2 ** 31
        check(np.array_equal(left, right), f'SPORT{x}{ch}: left = right (mono)')
        # the same filters in Python, on the same input; the output runs
        # a fixed number of frames behind (the half buffer, the start)
        model = expected(len(left) + 700) * g
        err, lag = min((np.max(abs(left[-1024:] - model[len(left) - 1024 - L:len(left) - L])), L)
                       for L in range(0, 700))
        if g != 1.0:
            check(af_sent is not None and af_sent < len(out) - 2 * 1536,
                  f'SPORT{x}{ch}: the AF word came {af_sent} words in, before the part checked')
        check(err < 1e-5, f'SPORT{x}{ch}: = the Python model {lag} frames later '
                          f'(largest difference {err:.1e})')
        y = left[-1536:]                                # 1 kHz on a bin
        spec = np.abs(np.fft.rfft(y * np.hanning(1536))) / (1536 / 4)
        f = np.fft.rfftfreq(1536, 1 / 48000)
        at = lambda hz: spec[np.argmin(abs(f - hz))]
        want = TONE * GAIN * abs(deemph(1000) * lowpass(1000)) * g
        check(abs(at(1000) / want - 1) < 0.02,
              f'SPORT{x}{ch}: 1 kHz at {at(1000):.4f}, the filters say {want:.4f}')
        # the de-emphasis takes the pilot 13 dB down, the low-pass 70 dB
        check(at(19000) < at(1000) * PILOT / TONE * 0.001,
              f'SPORT{x}{ch}: 19 kHz pilot down to {at(19000):.5f}')
    out = got.get((6, 'A'), [])
    sent_ = [source(4, 'A', k, peek=True) for k in range(len(out))]
    check(len(out) > 512 and out[-256:] != [0] * 256 and set(out) <= set(sent_) | {0},
          f'SPORT4A -> SPORT6A unchanged: {len(out)} words')
    out = got.get((6, 'B'), [])
    check(len(out) > 512 and set(out[0::2]) == {0},
          f'SPORT6B slot 0: 0 ({len(out) // 2} frames)')

    # the band scope's sweep in SPORT6B's slot 1
    sc = out[1::2]
    hdr = [i for i, w in enumerate(sc) if w >> 30 == 1]
    print('scope sweeps made:', sim.rd(syms['_scope_sweeps']))
    check(len(hdr) >= 36, f'scope: {len(hdr)} header words')
    if len(hdr) >= 36:
        h0 = hdr[0]
        heads = sc[h0:h0 + 36]
        check([w >> 8 & 0xFF for w in heads] == list(range(36, 0, -1))
              and {w >> 16 & 0xF for w in heads} == {0xA},
              f'scope: header {heads[0]:08x} .. {heads[-1]:08x} (tag A, 36 .. 1)')
        data = sc[h0 + 36:h0 + 36 + 238]
        check(len(data) == 238 and all(w >> 30 == 2 for w in data),
              f'scope: {len(data)} data words, bits 31..30 = 10')
        bins = []
        for w in data:
            bins += [w >> 8 & 0x1FF, w >> 17 & 0x1FF]
        bins = np.array(bins[:475])
        want = (SCOPE_TONE_KHZ + 500) / 1000 * 475
        top = int(np.argmax(bins))
        print('scope bins:', ' '.join(f'{b:03x}' for b in bins[::25]))
        check(abs(top - want) <= 2 and bins[top] - np.median(bins) > 100,
              f'scope: the tone at bin {top} (want {want:.0f}), {bins[top]} over a median '
              f'of {np.median(bins):.0f}')
    check((2, 'A') not in got, 'SPORT2A (transmit IF) silent')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
