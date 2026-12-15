"""cocotb test of rtl/rx_scope.sv (through tb_rx_scope.sv, whose tb_adc.sv
makes the ADC's samples): a carrier frequency-modulated by 19 kHz, 7.5 kHz
deviation, the receiver tuned to it (FP_*), the scope's window 100 kHz
below it, 400 kHz wide (our words on RSPI3).
- The scope (SPORT3A): in the second burst (the first comes before the
  RAM has filled) the carrier is in the FFT bin it should be in, above
  the centre at a positive frequency: not mirrored, as src/dsp/scope.c
  draws them (the receiver's I/Q is mirrored).
- The composite (SPORT4B): four 16-bit samples a frame, oldest first,
  make a clean 19 kHz sine at the level the deviation gives.
The frequencies are in the testbench DCO's own terms (cycles a sample), so
its clock being a little off 64.512 MHz does not matter."""
import math
import sys
from pathlib import Path

import numpy as np
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge

from test_fp_freq import send_hz
from test_rspi_word import send_word
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "model"))
import ddc  # noqa: E402
import scope  # noqa: E402

HZ = 7_000_000
SPAN = 400e3
BELOW = 100e3                           # the window's centre under the carrier
MOD, DEV = 19e3, 7.5e3


def turn(hz):
    """Hz as a step a DCO sample, 2^32 a turn"""
    return round(hz / ddc.FS * 2**32) % 2**32


async def receive2(dut, frames):
    """[(rxif..., wfm (s0, s1), scif (s0, s1))] of whole frames, as I2S"""
    lines = ("DFR_WFM", "DFR_SCIF")
    samples = []
    for _ in range(64 * (frames + 2)):
        await RisingEdge(dut.BCLK)
        samples.append((int(dut.FRM.value),) + tuple(int(getattr(dut, n).value) for n in lines))
    out = {n: [] for n in lines}
    for i in range(1, len(samples) - 32):
        if samples[i][0] != samples[i - 1][0]:
            for j, n in enumerate(lines):
                w = 0
                for s in samples[i + 1:i + 33]:
                    w = w << 1 | s[1 + j]
                out[n].append((0 if samples[i][0] == 0 else 1, w))
    res = {}
    for n in lines:
        ws = out[n]
        while ws and ws[0][0] != 0:
            ws.pop(0)
        res[n] = [(ws[k][1], ws[k + 1][1]) for k in range(0, len(ws) - 1, 2)]
    return res


def s16(v):
    return v - 65536 if v >= 32768 else v


def s24(w):
    v = w >> 8
    return v - (1 << 24) if v >= 1 << 23 else v


@cocotb.test()
async def scope_and_composite(dut):
    for s in ("DSPCK", "DSPR", "RBT_CK", "RBT_CS", "RBT_DI", "FP_CLK", "FP_STB"):
        getattr(dut, s).value = 0
    dut.DSPCS.value = 1
    dut.FP_TXD.value = 1
    dut.amp.value = 12000
    dut.inc.value = ddc.inc_of(HZ)
    dut.mod_inc.value = turn(MOD)
    dut.dev.value = turn(DEV)
    cocotb.start_soon(Clock(dut.clk4, 3876, unit="ps").start())
    # MCLK exactly 21 clk4 (1344 DCOs a frame, as on the radio, where both
    # come from the TCXO): no frame slips
    cocotb.start_soon(Clock(dut.X_T9, 21 * 3876, unit="ps").start())
    await send_hz(dut, HZ)
    r, shift = scope.settings(SPAN)
    centre = int(HZ - BELOW)
    await send_word(dut, 0x16000000 | centre)
    await send_word(dut, 0x18000000 | shift << 16 | r)
    got = await receive2(dut, 2700)

    # the scope: a whole burst well after the settings (the one at frame
    # 4 went while they were being sent, before the RAM had filled)
    sc = got["DFR_SCIF"]
    marks = [k for k, w in enumerate(sc) if w == (0x7FFFFF00, 0x7FFFFF00) and k + 1025 <= len(sc)]
    assert marks and marks[-1] > 1000, marks
    b = sc[marks[-1] + 1:marks[-1] + 1025]
    assert len(b) == 1024
    z = np.array([complex(s24(a), s24(c)) for a, c in b])
    Z = np.abs(np.fft.fft(z * np.hanning(1024)))
    k = int(np.argmax(Z))
    k = k - 1024 if k >= 512 else k
    want = BELOW / (ddc.FS / r) * 1024
    dut._log.info(f"scope: R {r} shift {shift}, carrier in FFT bin {k} (want +{want:.1f}), "
                  f"peak {20 * math.log10(Z.max() / np.median(Z)):.0f} dB over the median")
    assert abs(k - want) <= 1.5, (k, want)     # not mirrored (scope.c)

    # the composite: after the filters have filled, four samples a frame
    w = got["DFR_WFM"][300:]
    x = []
    for a, c in w:
        x += [s16(a >> 16), s16(a & 0xFFFF), s16(c >> 16), s16(c & 0xFFFF)]
    x = np.array(x, dtype=float)
    n = np.arange(len(x))
    f = MOD / ddc.FS * 336                  # cycles a 192 kHz sample
    A = np.vstack([np.cos(2 * np.pi * f * n), np.sin(2 * np.pi * f * n), np.ones(len(x))]).T
    coef, *_ = np.linalg.lstsq(A, x, rcond=None)
    amp = math.hypot(coef[0], coef[1])
    rest = x - A @ coef
    want_amp = turn(DEV) * 84 * 2 / 65536   # d's swing, doubled, top 16 bits
    dut._log.info(f"composite: {len(x)} samples, 19 kHz at {amp:.0f} (want {want_amp:.0f}), "
                  f"the rest {20 * math.log10(rest.std() / amp):.1f} dB")
    assert abs(amp / want_amp - 1) < 0.03, (amp, want_amp)
    assert rest.std() < amp * 0.02
