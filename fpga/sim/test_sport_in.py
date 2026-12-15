"""cocotb test of rtl/sport_in.sv: frames sent bit by bit as
rtl/sport_out.sv sends them (and as the SHARC's SPORT2A does), count from
0 to 255 at MCLK; each frame's two words come back whole."""
import random

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import FallingEdge, RisingEdge, ReadOnly


@cocotb.test()
async def frames_come_back(dut):
    rnd = random.Random(3)
    frames = [(rnd.getrandbits(32), rnd.getrandbits(32)) for _ in range(6)]
    cocotb.start_soon(Clock(dut.clk, 81.4, unit="ns").start())
    dut.sd.value = 0
    dut.count.value = 0
    got = []
    sd = 0
    for n in range(256 * (len(frames) + 1) + 8):
        count = n % 256
        f = n // 256
        await FallingEdge(dut.clk)
        dut.count.value = count
        dut.sd.value = sd
        await RisingEdge(dut.clk)
        # as sport_out.sv: at count[1:0] = 11 the line takes the next bit
        if count & 3 == 3:
            s0, s1 = frames[f] if f < len(frames) else (0, 0)
            bit = 31 - ((count >> 2) & 31)
            sd = (s0 if count & 128 else s1) >> bit & 1
        await ReadOnly()
        if int(dut.got.value):
            got.append((int(dut.slot0.value), int(dut.slot1.value)))
    # the first "got" comes before any whole frame; then frame k at k + 1
    assert got[1:1 + len(frames) - 1] == frames[:len(frames) - 1], (got[:4], frames[:3])
