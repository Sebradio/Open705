"""cocotb test of rtl/cic_var.sv against fpga/model/scope.py: random input
at full scale, the decimations and shifts the ARM picks for several
spans (scope.settings), every output bit for bit."""
import random
import sys
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, FallingEdge, ReadOnly

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "model"))
import scope  # noqa: E402


def signed(v, bits):
    v = int(v)
    return v - (1 << bits) if v >= 1 << (bits - 1) else v


async def run(dut, x, r, shift):
    """x[n] at clock n, tick every r-th clock (from r - 1); y after each tick"""
    ys, ticks = [], []
    await FallingEdge(dut.clk)
    dut.shift.value = shift
    for n, v in enumerate(x):
        await FallingEdge(dut.clk)
        t = n % r == r - 1
        dut.x.value = v
        dut.tick.value = int(t)
        await RisingEdge(dut.clk)
        await ReadOnly()
        if int(dut.done.value):
            ys.append(signed(dut.y.value, 24))
        if t:
            ticks.append(n)
    for _ in range(3):                  # the last tick's y comes two clocks on
        await FallingEdge(dut.clk)
        dut.tick.value = 0
        await RisingEdge(dut.clk)
        await ReadOnly()
        if int(dut.done.value):
            ys.append(signed(dut.y.value, 24))
    return ys, ticks


@cocotb.test()
async def cic_var_is_the_model(dut):
    rnd = random.Random(11)
    dut.x.value = 0
    dut.tick.value = 0
    dut.shift.value = 0
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    for span in (32.256e6, 20e6, 2e6, 200e3):
        r, shift = scope.settings(span)
        n = r * 40
        x = [rnd.choice((-131072, 131071)) if rnd.random() < 0.2 else rnd.randint(-131072, 131071)
             for _ in range(n)]
        # the registers carry on from the run before: give the model the
        # same history by running both from the start of this one only
        # after a flush of zeros long enough for the combs (5 ticks)
        flush = [0] * (r * 6)
        ys, ticks = await run(dut, flush + x, r, shift)
        want = scope.cic(flush + x, ticks, shift)
        # the first few outputs carry the earlier run's state; compare the rest
        got, want = ys[8:], want[8:]
        bad = [(k, a, b) for k, (a, b) in enumerate(zip(got, want)) if a != b]
        assert not bad and len(got) == len(want), (span, r, shift, bad[:4])
        dut._log.info(f"span {span / 1e3:.0f} kHz: R {r}, shift {shift}, {len(got)} outputs as the model's")
