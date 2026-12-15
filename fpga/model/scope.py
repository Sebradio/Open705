"""The band scope's chain (docs/fpga/PLAN.md step 11) in numpy, bit for bit
as fpga/rtl does it, and how the ARM picks its settings.

After a third NCO and mixer (ddc.py's, at the window's centre):
  CIC   4 stages, decimation R from 1 to 16384 set while it runs; 74-bit
        registers; y = (c >>> shift) kept to 24 bits (wrapping)
  burst the newest 1024 samples every 1600 frames (scope_burst.sv)
The sample rate is 64.512 MHz / R; the ARM picks R so that the span is at
most 1 / MARGIN of it (the CIC's droop and the FFT's edges stay off the
screen), and shift so that a full-scale input keeps its top bits. R = 1
(no decimation, 64.512 MHz complex) is the whole 0 .. 32.256 MHz, the
NCO at its middle.
"""
import math

import ddc

N = 4
W = 74
MARGIN = 1.25                   # sample rate / span, at least


def settings(span_hz):
    """(R, shift) for a span of @span_hz Hz"""
    r = int(ddc.FS / (span_hz * MARGIN))
    r = max(1, min(16384, r))
    growth = math.ceil(N * math.log2(r))        # the top bit of R^4
    return r, max(0, growth - 6)


def cic(x, ticks, shift):
    """cic_var.sv, clock by clock: @x the input each clock, @ticks the clocks
    where tick is high; y after each tick"""
    m = 1 << W
    a, z, c = [0] * N, [0] * N, [0] * N
    ticks = set(ticks)
    out = []
    for n, v in enumerate(x):
        if n in ticks:
            ins = [a[N - 1]] + c[:-1]
            c = [(ins[k] - z[k]) % m for k in range(N)]
            z = ins
            y = c[N - 1] - m if c[N - 1] >= m // 2 else c[N - 1]
            y = (y >> shift) % (1 << 24)
            out.append(y - (1 << 24) if y >= 1 << 23 else y)
        a = [(a[0] + int(v)) % m] + [(a[k] + a[k - 1]) % m for k in range(1, N)]
    return out


def gain(r, shift):
    """what the CIC multiplies by: R^4 / 2^shift"""
    return r ** N / 2 ** shift


if __name__ == "__main__":
    for span in (5e3, 50e3, 1e6, 4.7e6, 20e6, 32.256e6):
        r, s = settings(span)
        print(f"span {span / 1e3:8.1f} kHz: R {r:5d}, rate {ddc.FS / r / 1e3:9.1f} kHz, shift {s:2d}, "
              f"gain {gain(r, s):5.1f}")
