"""cocotb test of rtl/cic.sv against fpga/model/ddc.py: random input at
full scale (the registers must wrap and still give the true result), a
tick every 336 clocks, every output bit for bit; and a DC input comes out
with the CIC's gain."""
import random
import sys
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, FallingEdge, ReadOnly

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "model"))
import ddc  # noqa: E402


def signed(v, bits):
    v = int(v)
    return v - (1 << bits) if v >= 1 << (bits - 1) else v


async def run(dut, x, first):
    """x[n] in at clock n, tick at first, first + 336, ...; y after each tick"""
    dut.x.value = 0
    dut.tick.value = 0
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    ys, ticks = [], []
    for n, v in enumerate(x):
        await FallingEdge(dut.clk)
        t = n >= first and (n - first) % ddc.R == 0
        dut.x.value = v
        dut.tick.value = int(t)
        await RisingEdge(dut.clk)
        if t:
            ticks.append(n)
            await ReadOnly()
            ys.append(signed(dut.y.value, 24))
    return ys, ticks


@cocotb.test()
async def cic_is_the_model(dut):
    rnd = random.Random(5)
    x = [rnd.choice((-131072, 131071)) if rnd.random() < 0.3 else rnd.randint(-131072, 131071)
         for _ in range(336 * 14)]
    ys, ticks = await run(dut, x, 100)
    want = ddc.cic(x, ticks)
    assert ys == want, [(k, a, b) for k, (a, b) in enumerate(zip(ys, want)) if a != b][:5]


@cocotb.test()
async def dc_gain(dut):
    x = [1000] * (336 * 10)
    ys, _ = await run(dut, x, 7)
    # once the pipeline is full: 1000 * 336^5 / 2^CIC_SHIFT
    assert ys[-1] == (1000 * 336**5) >> ddc.CIC_SHIFT, ys[-4:]
