"""The HF receiver of docs/fpga/PLAN.md step 8 in numpy, bit for bit as
fpga/rtl does it, and the tables the RTL reads.

    python3 fpga/model/ddc.py          writes rtl/nco_cos.hex and
                                       rtl/fir_taps.hex, prints the filter

The chain, all at the ADC's clock (64.512 MHz) until the CIC's output:
  NCO      phase += inc each clock (32 bits); cos and sin from one table
           of 4096 18-bit values: cos at phase[31:20], sin at that - 1024
  mixer    i = s * cos >>> 16, q = s * sin >>> 16 (18 bits): a tone of
           amplitude A comes out at baseband with amplitude A
  CIC      5 stages, decimate by 336 to 192 kHz; 60-bit registers (18 +
           5 log2 336 = 59.98); out = bits 58..35 (24 bits): gain
           336^5 / 2^35 = 124.2
  FIR      127 taps (a 128th that is 0), decimate by 4 to 48 kHz: flat to
           18 kHz (the CIC's droop made up), down from 30 kHz on (what
           would fold into 0..18 kHz); taps of 18 bits, sum 2^18 * HF_GAIN;
           out = the sum >>> 18, 24 bits
The CIC's 6 dB more and HF_GAIN's 2 dB put the I/Q at stock's level: on
the radio (2026-12-14, our SHARC program on both FPGAs, a steady line on
10 MHz and the noise floor inside +-10 kHz) ours was 7.5 .. 8.2 dB below
stock's with 336^5 / 2^36 and unity FIR gain.
1344 ADC clocks a 48 kHz sample, exactly: FRM comes from the same TCXO.
"""
import sys
from pathlib import Path

import numpy as np

FS = 64_512_000                 # the ADC's clock
R = 336                         # CIC decimation: 192 kHz
N = 5                           # CIC stages
D = 4                           # FIR decimation: 48 kHz
TAPS = 128                      # the FIR's RAM and ROM; tap 127 is 0
PASS, STOP = 18_000, 30_000     # Hz at the FIR's input rate, 192 kHz
COS_BITS = 18                   # the NCO table's values
TAP_BITS = 18
TAP_SUM = 1 << 18               # the taps' sum: unity gain at DC
CIC_SHIFT = 35                  # bits dropped at the CIC's output
HF_GAIN = 10 ** (2 / 20)        # the step-8 FIR's gain at DC: 2 dB
RTL = Path(__file__).resolve().parents[1] / "rtl"


def wrap(x, bits):
    """x as a two's complement number of @bits bits (the registers wrap)"""
    m = 1 << bits
    x = np.asarray(x, dtype=object) % m
    return np.where(x >= m // 2, x - m, x)


# ---- the tables -----------------------------------------------------------

def cos_table():
    a = np.arange(4096)
    return np.round(((1 << (COS_BITS - 1)) - 1) * np.cos(2 * np.pi * a / 4096)).astype(np.int64)


def cic_gain(f, r=R):
    """the CIC's response (DC = 1) at @f Hz, decimating by @r (336: to 192
    kHz)"""
    x = np.asarray(f, dtype=float) / (FS / r)
    with np.errstate(invalid="ignore", divide="ignore"):
        g = np.sin(np.pi * x) / (r * np.sin(np.pi * x / r))
    return np.where(x == 0, 1.0, np.abs(g)) ** N


def design(taps, fs, pas, stop, want, gain=1.0):
    """@taps - 1 linear-phase taps (and a last one that is 0) at rate @fs,
    least squares: want(f) to @pas Hz, 0 from @stop on (weighted 1000);
    scaled to integers summing to TAP_SUM * @gain. Returns the integers
    and the float design."""
    m = (taps - 1) // 2                         # the centre tap
    f = np.linspace(0, fs / 2, 4000)
    keep = (f <= pas) | (f >= stop)
    f = f[keep]
    d = np.where(f <= pas, want(f), 0.0)
    w = np.where(f <= pas, 1.0, 1000.0)
    # H(f) = a0 + 2 sum_k a_k cos(2 pi f k / fs), a_k = h[m - k] = h[m + k]
    k = np.arange(m + 1)
    A = np.cos(2 * np.pi * np.outer(f, k) / fs) * np.where(k == 0, 1, 2)
    a, *_ = np.linalg.lstsq(A * w[:, None], d * w, rcond=None)
    h = np.concatenate([a[:0:-1], a])
    h = h / h.sum()
    total = round(TAP_SUM * gain)
    q = np.round(h * total).astype(np.int64)
    q[m] += total - q.sum()                     # the sum exactly that
    assert np.abs(q).max() < 1 << (TAP_BITS - 1)
    return np.concatenate([q, [0]]), h


def fir_taps():
    """step 8's FIR: 127 taps at 192 kHz, 1 / the CIC's droop to PASS, 0
    from STOP on"""
    return design(TAPS, FS / R, PASS, STOP, lambda f: 1 / cic_gain(f), HF_GAIN)


def response(taps, f, fs=FS / R):
    """the integer FIR's gain (DC = 1) at @f Hz, at rate @fs (192 kHz)"""
    n = np.arange(len(taps))
    return np.abs(np.exp(-2j * np.pi * np.outer(f, n) / fs) @ taps) / TAP_SUM


# ---- the chain, bit for bit -------------------------------------------------

def inc_of(hz):
    """tune.sv: the NCO's step for @hz, (hz * K + 2^23) >> 24"""
    K = round((1 << 56) / FS)
    return (hz * K + (1 << 23)) >> 24


def mix(s, inc, phase0=0):
    """ddc_mix.sv: samples @s (16-bit ints), NCO step @inc. The table
    value for sample n comes from the phase before sample n's step:
    phase_n = phase0 + n inc."""
    s = np.asarray(s, dtype=object)
    n = np.arange(len(s), dtype=object)
    ph = (phase0 + n * inc) % (1 << 32)
    a = np.array([int(p) >> 20 for p in ph])
    t = cos_table()
    c, sn = t[a], t[(a - 1024) % 4096]
    i = np.array([int(x) * int(y) >> 16 for x, y in zip(s, c)], dtype=object)
    q = np.array([int(x) * int(y) >> 16 for x, y in zip(s, sn)], dtype=object)
    return i, q


def cic(x, ticks, shift=CIC_SHIFT):
    """cic.sv on one channel, clock by clock: @x the input at each clock,
    @ticks the clocks where tick is high. Every register takes its new
    value from the old ones (non-blocking): the integrators each clock, the
    combs at a tick, each comb stage from the stage before's register (so
    the combs are a pipeline, a tick per stage). Returns y after each
    tick."""
    m = 1 << 60
    a = [0] * N                 # integrators
    z = [0] * N                 # each comb's delay
    c = [0] * N                 # each comb's output
    ticks = set(ticks)
    out = []
    for n, v in enumerate(x):
        if n in ticks:
            ins = [a[N - 1]] + c[:-1]
            c = [(ins[k] - z[k]) % m for k in range(N)]
            z = ins
            y = c[N - 1] - m if c[N - 1] >= m // 2 else c[N - 1]
            out.append(y >> shift)
        a = [(a[0] + int(v)) % m] + [(a[k] + a[k - 1]) % m for k in range(1, N)]
    return out


def fir(x, taps=None, d=D):
    """fir.sv: @x the complex samples in (pairs of ints); an output after
    every @d-th input (inputs d - 1, 2d - 1, ...): sum_k tap[k] x[n - k],
    each of I and Q >>> 18, kept to 24 bits. @taps: step 8's by default."""
    if taps is None:
        taps, _ = fir_taps()
    xi = [int(v[0]) for v in x]
    xq = [int(v[1]) for v in x]
    out = []
    lim = (1 << 23) - 1
    for n in range(d - 1, len(x), d):
        si = sum(int(taps[k]) * xi[n - k] for k in range(len(taps)) if n - k >= 0)
        sq = sum(int(taps[k]) * xq[n - k] for k in range(len(taps)) if n - k >= 0)
        out.append(tuple(max(-lim - 1, min(lim, s >> 18)) for s in (si, sq)))
    return out


def write_tables():
    t = cos_table()
    (RTL / "nco_cos.hex").write_text("".join(f"{v & 0x3FFFF:05X}\n" for v in t), newline="\n")
    taps, h = fir_taps()
    (RTL / "fir_taps.hex").write_text("".join(f"{v & 0x3FFFF:05X}\n" for v in taps), newline="\n")
    f = np.array([0, 3000, 10000, 15000, 18000, 21000, 24000, 30000, 40000, 60000, 96000])
    total = response(taps, f) * cic_gain(f)
    print(f"taps: {len(taps)}, largest {np.abs(taps).max()}, sum {taps.sum()}")
    for fr, g in zip(f, total):
        print(f"  {fr / 1000:5.1f} kHz  CIC + FIR {20 * np.log10(max(g, 1e-12)):8.2f} dB")
    fs = np.linspace(STOP, FS / R / 2, 2000)
    print(f"  worst from {STOP / 1000:.0f} kHz: {20 * np.log10(response(taps, fs).max()):.1f} dB (FIR alone)")
    fp = np.linspace(0, PASS, 500)
    g = 20 * np.log10(response(taps, fp) * cic_gain(fp))
    print(f"  ripple to {PASS / 1000:.0f} kHz: {g.min():.3f} .. {g.max():.3f} dB")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        sys.exit(__doc__)
    write_tables()
