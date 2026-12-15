"""Wide FM, docs/fpga/PLAN.md step 9, in numpy, bit for bit as fpga/rtl
does it, and its tables.

    python3 fpga/model/wfm.py          writes rtl/wfm_chan.hex and
                                       rtl/wfm_audio.hex, prints the filters

After step 8's NCO and mixer (ddc.py), a second chain:
  CIC      5 stages, decimate by 84 to 768 kHz; out = bits 49..26 of the
           60-bit registers (gain 84^5 / 2^26 = 62.3), as step 8's 336
           with 36
  channel  63 taps (+ a 0) at 768 kHz, no decimation: flat to 100 kHz (the
           CIC's droop made up), down from 150 kHz on (the next station is
           200 kHz away)
  disc     the angle of each sample (CORDIC, 24 steps; 2^32 = a turn), and
           its change from the sample before: d = angle[n] - angle[n-1],
           32 bits, so +-2^31 = +-pi a sample = +-384 kHz. 75 kHz of
           deviation is about 0.2 of full scale
  x2       2 d >>> 8, clipped to 24 bits: full scale +-192 kHz, as
           stock's FPGA sends it (measured 2026-12-14)
  audio    255 taps (+ a 0) on that, decimate by 16 to 48 kHz: flat to
           15 kHz, down from 33 kHz on (what would fold below 15 kHz: the
           stereo difference signal, RDS)
The audio goes out as SPORT4B slot 0, its 24 bits at the top; our SHARC
program (src/dsp/wfm.c) does the de-emphasis and the 15 kHz low-pass.
"""
import math
import sys

import numpy as np

import ddc

R = 84                          # CIC decimation: 768 kHz
CIC_SHIFT = 26
FS_W = ddc.FS / R               # 768 kHz
CHAN_TAPS, CHAN_PASS, CHAN_STOP = 64, 100_000, 150_000
AUDIO_TAPS, AUDIO_PASS, AUDIO_STOP, AUDIO_D = 256, 15_000, 33_000, 16
MPX_TAPS, MPX_PASS, MPX_STOP, MPX_D = 64, 60_000, 132_000, 4
ITER = 24                       # CORDIC steps
ATAN = [round(math.atan(2.0 ** -i) / (2 * math.pi) * 2**32) for i in range(ITER)]


def chan_taps():
    return ddc.design(CHAN_TAPS, FS_W, CHAN_PASS, CHAN_STOP, lambda f: 1 / ddc.cic_gain(f, R))


def audio_taps():
    return ddc.design(AUDIO_TAPS, FS_W, AUDIO_PASS, AUDIO_STOP, lambda f: np.ones_like(f))


def mpx_taps():
    """step 11's (rx_scope.sv): the whole composite, 768 to 192 kHz, flat to
    60 kHz (pilot, stereo, RDS), down from 132 kHz (what folds below 60)"""
    return ddc.design(MPX_TAPS, FS_W, MPX_PASS, MPX_STOP, lambda f: np.ones_like(f))


def mpx(d):
    """rx_scope.sv's composite at 192 kHz: 2 d >>> 8 clipped (as the audio),
    the MPX filter, then its top 16 bits (>>> 8), 4 a frame"""
    lim = (1 << 23) - 1
    a = ddc.fir([(max(-lim - 1, min(lim, v >> 7)), 0) for v in d], mpx_taps()[0], MPX_D)
    return [v[0] >> 8 for v in a]


def angle(xi, xq):
    """fm_disc.sv's CORDIC: the angle of xi + j xq (24-bit ints), 32 bits a
    turn. Into the right half plane first (pi added), then ITER steps that
    turn y to 0, each adding or taking off atan(2^-i)."""
    x, y = xi << 6, xq << 6
    a = 0
    if x < 0:
        x, y, a = -x, -y, 1 << 31
    for i in range(ITER):
        if y >= 0:
            x, y, a = x + (y >> i), y - (x >> i), a + ATAN[i]
        else:
            x, y, a = x - (y >> i), y + (x >> i), a - ATAN[i]
    return a % (1 << 32)


def disc(z):
    """the angle's change, sample to sample: signed 32 bits"""
    out, prev = [], 0
    for xi, xq in z:
        a = angle(int(xi), int(xq))
        d = (a - prev) % (1 << 32)
        out.append(d - (1 << 32) if d >= 1 << 31 else d)
        prev = a
    return out


def chain(i, q, ticks):
    """mixer outputs @i, @q (each clock) to the audio: the CICs (ticks at
    clocks @ticks), the channel filter, the discriminator, the audio
    filter. Returns the 24-bit audio samples."""
    ci = ddc.cic(i, ticks, CIC_SHIFT)
    cq = ddc.cic(q, ticks, CIC_SHIFT)
    ch = ddc.fir(list(zip(ci, cq)), chan_taps()[0], 1)
    d = disc(ch)
    lim = (1 << 23) - 1
    a = ddc.fir([(max(-lim - 1, min(lim, v >> 7)), 0) for v in d], audio_taps()[0], AUDIO_D)
    return [v[0] for v in a]


def write_tables():
    for name, (taps, _), fs, pas, stop, comp in (
            ("wfm_chan", chan_taps(), FS_W, CHAN_PASS, CHAN_STOP, lambda f: ddc.cic_gain(f, R)),
            ("wfm_audio", audio_taps(), FS_W, AUDIO_PASS, AUDIO_STOP, lambda f: np.ones_like(f)),
            ("wfm_mpx", mpx_taps(), FS_W, MPX_PASS, MPX_STOP, lambda f: np.ones_like(f))):
        (ddc.RTL / f"{name}.hex").write_text("".join(f"{v & 0x3FFFF:05X}\n" for v in taps), newline="\n")
        fp = np.linspace(0, pas, 400)
        g = 20 * np.log10(ddc.response(taps, fp, fs) * comp(fp))
        fsb = np.linspace(stop, fs / 2, 4000)
        worst = 20 * np.log10(ddc.response(taps, fsb, fs).max())
        print(f"{name}: {len(taps)} taps, largest {np.abs(taps).max()}; to {pas / 1000:.0f} kHz "
              f"{g.min():.3f} .. {g.max():.3f} dB; from {stop / 1000:.0f} kHz at most {worst:.1f} dB")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        sys.exit(__doc__)
    write_tables()
