"""cocotb test of rtl/ddc_mix.sv against fpga/model/ddc.py: random
samples, a fixed step, every output bit for bit. The phase runs from the
first clock, before the samples start, so the test finds how many steps
it had taken and the latency, then wants every output the model's."""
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


@cocotb.test()
async def mixer_is_the_model(dut):
    rnd = random.Random(8)
    inc = ddc.inc_of(7_074_321)
    dut.inc.value = inc
    dut.s.value = 0
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    n = 3000
    s = [rnd.randint(-32768, 32767) for _ in range(n)]
    s[:4] = [-32768, 32767, -32768, 32767]      # the extremes
    got = []
    for k in range(n + 4):
        await FallingEdge(dut.clk)
        dut.s.value = s[k] if k < n else 0
        await RisingEdge(dut.clk)
        await ReadOnly()
        got.append((signed(dut.i.value, 18), signed(dut.q.value, 18)))
    for steps in range(12):
        i, q = ddc.mix(s[:50], inc, steps * inc)
        want = [(int(a), int(b)) for a, b in zip(i, q)]
        for lat in range(1, 4):
            if got[lat:lat + 50] == want:
                break
        else:
            continue
        break
    else:
        raise AssertionError(f"no phase and latency fit: {got[:6]}")
    i, q = ddc.mix(s, inc, steps * inc)
    want = [(int(a), int(b)) for a, b in zip(i, q)]
    out = got[lat:lat + n]
    bad = [(k, out[k], want[k]) for k in range(n) if out[k] != want[k]]
    assert not bad, bad[:5]
    dut._log.info(f"latency {lat}, {n} outputs as the model's")
