"""cocotb test of rtl/wfm_rx.sv, wide FM through the whole design: the
testbench plays the AD9266 with a carrier at the NCO's frequency,
frequency-modulated by a tone (75 kHz deviation), and the sub-CPU (the
frequency on FP_*), and reads SPORT4B as the SHARC would. The tone must
come out at its frequency with the level the deviation gives: d is 2^32
a turn per 768 kHz sample, the audio 2 d's top 24 bits.

As test_hf_rx.py, the frequencies are in the testbench DCO's own terms
(cycles a sample), so its 64.516 MHz does not matter."""
import math

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, ClockCycles

from test_fp_freq import send_hz
from test_patterns import receive
from test_hf_rx import put, halves, MCLK_NS, DCO_PS
import ddc

HZ = 1_000_000
A = 10000
DEV = 75e3 / ddc.FS                     # the deviation, cycles a sample
TONE = 1 / 48                           # cycles a 48 kHz sample: "1 kHz"


async def adc(dut):
    fc = ddc.inc_of(HZ) / 2**32
    q = DCO_PS // 4
    ph = 0.0
    m = 0

    def sample(ph):
        return halves(round(A * math.cos(2 * math.pi * ph)))

    cur_ph = ph
    while True:
        nxt_ph = cur_ph + fc + DEV * math.sin(2 * math.pi * TONE * m / 1344)
        cur, nxt = sample(cur_ph), sample(nxt_ph)
        put(dut, cur[0])
        await Timer(q, "ps")
        dut.X_T8.value = 1
        await Timer(q, "ps")
        put(dut, nxt[1])
        await Timer(q, "ps")
        dut.X_T8.value = 0
        await Timer(q, "ps")
        cur_ph = nxt_ph % 1.0
        m += 1


@cocotb.test()
async def tone_comes_out(dut):
    for s in ("DSPCK", "DSPR", "RBT_CK", "RBT_CS", "RBT_DI", "FP_CLK", "FP_STB"):
        getattr(dut, s).value = 0
    dut.DSPCS.value = 1
    dut.FP_TXD.value = 1
    put(dut, 0)
    cocotb.start_soon(Clock(dut.X_T9, MCLK_NS, unit="ns").start())
    cocotb.start_soon(adc(dut))
    await send_hz(dut, HZ)
    # CICs, the channel filter and the audio filter's 256 taps filled
    await ClockCycles(dut.X_T8, 84 * 400)
    got = await receive(dut, "DFR_WFM", 96)
    x = []
    for s0, s1 in got:
        assert s1 == 0 and s0 & 0xFF == 0
        x.append((s0 >> 8) - (1 << 24) if s0 >> 31 else s0 >> 8)
    n = len(x)
    assert n >= 90
    # fit the tone: a cos + b sin at TONE, and what is left
    c = [math.cos(2 * math.pi * TONE * k) for k in range(n)]
    s = [math.sin(2 * math.pi * TONE * k) for k in range(n)]
    a = 2 * sum(v * w for v, w in zip(x, c)) / n
    b = 2 * sum(v * w for v, w in zip(x, s)) / n
    amp = math.hypot(a, b)
    rest = [v - a * w - b * u for v, w, u in zip(x, c, s)]
    rms = math.sqrt(sum(v * v for v in rest) / n)
    want = 2 * DEV * 84 * 2**24         # the turn a 768 kHz sample, doubled, top 24 bits
    dut._log.info(f"{n} samples: tone {amp:.0f} (want {want:.0f}), the rest rms {rms:.0f} "
                  f"({20 * math.log10(rms / amp):.1f} dB)")
    assert abs(amp / want - 1) < 0.02, (amp, want)
    assert rms < amp * 0.01             # 40 dB clean, with frames slipped now and then
