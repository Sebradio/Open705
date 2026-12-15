"""cocotb test of rtl/fir.sv against fpga/model/ddc.py: random 24-bit
I and Q in (full scale too, to reach the clipping), every output bit for
bit; a tone in its stopband comes out more than 80 dB down."""
import math
import random
import sys
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, FallingEdge, ReadOnly

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "model"))
import ddc  # noqa: E402

GAP = 150                               # clocks between inputs (336 on the radio)


def signed(v, bits):
    v = int(v)
    return v - (1 << bits) if v >= 1 << (bits - 1) else v


async def run(dut, x):
    dut.tick.value = 0
    dut.xi.value = 0
    dut.xq.value = 0
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    out = []
    for v in x:
        for c in range(GAP):
            await FallingEdge(dut.clk)
            dut.tick.value = int(c == 0)
            if c == 0:
                dut.xi.value, dut.xq.value = v
            await ReadOnly()
            if int(dut.done.value):
                out.append((signed(dut.yi.value, 24), signed(dut.yq.value, 24)))
    for _ in range(GAP):                # the last run
        await RisingEdge(dut.clk)
        await ReadOnly()
        if int(dut.done.value):
            out.append((signed(dut.yi.value, 24), signed(dut.yq.value, 24)))
    return out


@cocotb.test()
async def fir_is_the_model(dut):
    rnd = random.Random(3)
    lim = 1 << 23
    x = []
    for n in range(400):
        if 100 <= n < 160:              # full scale, alternating: clipping
            v = (lim - 1, -lim) if n % 2 else (-lim, lim - 1)
            x.append((v[0] if n % 4 < 2 else -lim, v[1]))
        else:
            x.append((rnd.randint(-lim, lim - 1), rnd.randint(-lim, lim - 1)))
    got = await run(dut, x)
    want = ddc.fir(x)
    assert len(got) == len(want), (len(got), len(want))
    bad = [(k, a, b) for k, (a, b) in enumerate(zip(got, want)) if a != b]
    assert not bad, bad[:5]


@cocotb.test()
async def stopband(dut):
    """a tone at 40 kHz (192 kHz in): what is left at 48 kHz"""
    a = 4_000_000
    x = [(round(a * math.cos(2 * math.pi * 40e3 * n / 192e3)),
          round(a * math.sin(2 * math.pi * 40e3 * n / 192e3))) for n in range(400)]
    got = await run(dut, x)
    tail = got[40:]                     # the RAM full of the tone
    peak = max(max(abs(i), abs(q)) for i, q in tail)
    assert peak < a * 1e-4, peak        # more than 80 dB down
