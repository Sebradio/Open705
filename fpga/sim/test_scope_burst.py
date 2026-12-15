"""cocotb test of rtl/scope_burst.sv: samples counting up come in at the
ADC's clock, fast (every 2nd clock: the writer is held while a burst goes)
and slower (every 1000th: 64.5 kHz, never held); each burst read off the slots must be
a marker, 1024 samples in a row, then idle words."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, FallingEdge, ReadOnly

MCLK_NS = 81.380


async def frames_clock(dut):
    """audio_clocks.sv's count: one up each MCLK"""
    c = 0
    while True:
        await RisingEdge(dut.clk)
        c = (c + 1) & 0xFF
        dut.count.value = c


async def samples(dut, every):
    n = 0
    k = 0
    while True:
        await FallingEdge(dut.wclk)
        k += 1
        if k == every:
            k = 0
            dut.wr.value = 1
            dut.si.value = n & 0x7FFFFF
            dut.sq.value = (-n) & 0xFFFFFF
            n += 1
        else:
            dut.wr.value = 0


async def burst(dut):
    """(slot0, slot1) of each frame, read where they stand (count 0), from
    the second marker on (the first burst comes before the RAM has filled):
    the marker, 1024 frames and 4 more"""
    out, marks = [], 0
    while len(out) < 1029:
        await RisingEdge(dut.clk)
        await ReadOnly()
        if int(dut.count.value) == 0:
            w = (int(dut.slot0.value), int(dut.slot1.value))
            if w == (0x7FFFFF00, 0x7FFFFF00):
                marks += 1
            if marks == 2:
                out.append(w)
    return out


async def check(dut, every, slow):
    dut.slow.value = int(slow)
    dut.count.value = 0
    dut.wr.value = 0
    cocotb.start_soon(Clock(dut.clk, MCLK_NS, unit="ns").start())
    cocotb.start_soon(Clock(dut.wclk, 15.5, unit="ns").start())
    cocotb.start_soon(frames_clock(dut))
    cocotb.start_soon(samples(dut, every))
    got = await burst(dut)
    s = got[1:1025]
    assert len(s) == 1024
    i = [(a >> 8) for a, _ in s]
    q = [(b >> 8) for _, b in s]
    assert all(a & 0xFF == 0 and b & 0xFF == 0 for a, b in s)
    bad = [(k, i[k], i[k + 1]) for k in range(len(i) - 1) if (i[k + 1] - i[k]) & 0x7FFFFF != 1]
    assert not bad, (len(bad), bad[:6])
    assert all((x + y) & 0xFFFFFF == 0 for x, y in zip(i, q))
    assert all(a == 0x80000000 and b == 0x80000000 for a, b in got[1025:])
    dut._log.info(f"{'slow' if slow else 'fast'}: 1024 samples in a row from {i[0]}, then idle")


@cocotb.test()
async def fast_burst(dut):
    await check(dut, 2, False)              # 32 MHz


@cocotb.test()
async def slow_burst(dut):
    await check(dut, 1000, True)            # 64.5 kHz: between 48 and 144
