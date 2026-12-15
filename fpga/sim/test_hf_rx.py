"""cocotb test of rtl/hf_rx.sv, the whole receiver: the testbench plays
the AD9266 (a tone, its bits on the eight lines as docs/fpga/PINS.md
has them) and the sub-CPU (the frequency on FP_*), and reads SPORT4A as
the SHARC would. The tone, 3 kHz above the tuned frequency, must come out
at -3 kHz (stock's mirrored spectrum) with the chain's gain.

sim/altpll.sv passes the DCO through (test_adc_snap.py), so here the DCO
takes the data, and the testbench moves the data a quarter period
earlier instead. Its DCO is 64.516 MHz, not 64.512: the frequencies below
are in the DCO's own terms (cycles a sample), so that does not matter."""
import math

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, ClockCycles

from test_fp_freq import send_hz
from test_patterns import receive
import ddc  # test_fp_freq puts fpga/model on the path

MCLK_NS = 81.380
DCO_PS = 15500
LINES = ["X_R3", "X_T3", "X_R5", "X_T5", "X_R6", "X_T6", "X_R7", "X_T7"]
HZ = 1_000_000                          # what the sub-CPU sends
A = 10000                               # the tone's amplitude, of 32768
OFFSET = 1 / 16                         # the tone above the NCO: cycles per 48 kHz sample


def put(dut, bits):
    for i, name in enumerate(LINES):
        getattr(dut, name).value = (bits >> i) & 1


def halves(s):
    """line i carries D(15-2i) in the DCO's low half, D(14-2i) in its high"""
    u = s & 0xFFFF
    odd = sum(((u >> (15 - 2 * i)) & 1) << i for i in range(8))
    even = sum(((u >> (14 - 2 * i)) & 1) << i for i in range(8))
    return even, odd


async def adc(dut):
    """the tone, a sample each DCO cycle: the even bits of sample m for the
    rising edge, then the odd bits of sample m + 1 for the falling edge"""
    f = ddc.inc_of(HZ) / 2**32 + OFFSET / 1344        # cycles per sample
    q = DCO_PS // 4
    m = 0
    nxt = halves(round(A * math.cos(2 * math.pi * f * m)))
    while True:
        cur = nxt
        nxt = halves(round(A * math.cos(2 * math.pi * f * (m + 1))))
        put(dut, cur[0])
        await Timer(q, "ps")
        dut.X_T8.value = 1
        await Timer(q, "ps")
        put(dut, nxt[1])
        await Timer(q, "ps")
        dut.X_T8.value = 0
        await Timer(q, "ps")
        m += 1


@cocotb.test()
async def tone_comes_out_mirrored(dut):
    for s in ("DSPCK", "DSPR", "RBT_CK", "RBT_CS", "RBT_DI", "FP_CLK", "FP_STB"):
        getattr(dut, s).value = 0
    dut.DSPCS.value = 1
    dut.FP_TXD.value = 1
    put(dut, 0)
    cocotb.start_soon(Clock(dut.X_T9, MCLK_NS, unit="ns").start())
    cocotb.start_soon(adc(dut))
    await send_hz(dut, HZ)
    # the CICs and the FIR filled: 128 inputs of 336 clocks, and some
    await ClockCycles(dut.X_T8, 336 * 150)
    got = await receive(dut, "DFR_RXIF", 48)
    z = []
    for s0, s1 in got:
        assert s0 & 0xFF == 0 and s1 & 0xFF == 0
        i = (s0 >> 8) - (1 << 24) if s0 >> 31 else s0 >> 8
        qv = (s1 >> 8) - (1 << 24) if s1 >> 31 else s1 >> 8
        z.append(complex(i, qv))
    assert len(z) >= 40
    taps, _ = ddc.fir_taps()
    gain = A * 336**5 / 2**ddc.CIC_SHIFT * taps.sum() / ddc.TAP_SUM     # the CIC's and the FIR's
    mags = [abs(v) for v in z]
    assert all(abs(m / gain - 1) < 0.03 for m in mags), (min(mags), max(mags), gain)
    # the turn from sample to sample: -1/16 cycle (mirrored), now and then
    # a frame doubled or missed where the testbench's two clocks slip
    steps = [math.atan2((b / a).imag, (b / a).real) / (2 * math.pi) for a, b in zip(z, z[1:])]
    good = [s for s in steps if abs(s + OFFSET) < 0.002]
    assert len(good) >= len(steps) - 2, steps
    dut._log.info(f"{len(z)} samples, |z| {min(mags):.0f}..{max(mags):.0f} (want {gain:.0f}), "
                  f"turn {sum(good) / len(good):+.5f} a sample (want {-OFFSET:+.5f})")
