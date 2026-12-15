"""cocotb test of rtl/fm_disc.sv against fpga/model/wfm.py: random
samples, every quadrant and the extremes, a sample every 84 clocks,
every output bit for bit; and a turning phasor gives its turn."""
import math
import random
import sys
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import FallingEdge, ReadOnly

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "model"))
import wfm  # noqa: E402


def signed(v, bits):
    v = int(v)
    return v - (1 << bits) if v >= 1 << (bits - 1) else v


async def run(dut, z):
    dut.tick.value = 0
    dut.xi.value = 0
    dut.xq.value = 0
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    out = []
    for v in z + [(0, 0)]:
        for c in range(84):
            await FallingEdge(dut.clk)
            dut.tick.value = int(c == 0)
            if c == 0:
                dut.xi.value, dut.xq.value = v
            await ReadOnly()
            if int(dut.done.value):
                out.append(signed(dut.d.value, 32))
    return out[:len(z)]


@cocotb.test()
async def disc_is_the_model(dut):
    rnd = random.Random(9)
    lim = 1 << 23
    z = [(-lim, 0), (lim - 1, 0), (0, -lim), (0, lim - 1), (-lim, -lim), (lim - 1, lim - 1),
         (-lim, lim - 1), (lim - 1, -lim), (0, 0), (1, 0), (-1, -1)]
    z += [(rnd.randint(-lim, lim - 1), rnd.randint(-lim, lim - 1)) for _ in range(300)]
    got = await run(dut, z)
    want = wfm.disc(z)
    bad = [(k, z[k], a, b) for k, (a, b) in enumerate(zip(got, want)) if a != b]
    assert len(got) == len(z) and not bad, bad[:5]


@cocotb.test()
async def turn_is_the_frequency(dut):
    """a phasor turning 0.1 of a turn a sample: d = 0.1 * 2^32"""
    a = 3_000_000
    z = [(round(a * math.cos(2 * math.pi * 0.1 * n)), round(a * math.sin(2 * math.pi * 0.1 * n)))
         for n in range(50)]
    got = await run(dut, z)
    for d in got[2:]:
        assert abs(d / 2**32 - 0.1) < 1e-5, d / 2**32
