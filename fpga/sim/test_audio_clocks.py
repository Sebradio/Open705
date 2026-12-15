"""cocotb test of rtl/audio_clocks.sv: the ratios and edges of BCLK and FRM."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, FallingEdge, ClockCycles

MCLK_NS = 81.380                # 12.288 MHz


async def start(dut):
    cocotb.start_soon(Clock(dut.clk, MCLK_NS, unit="ns").start())
    await ClockCycles(dut.clk, 4)


@cocotb.test()
async def bclk_is_mclk_over_4(dut):
    await start(dut)
    samples = []
    for _ in range(256):
        await RisingEdge(dut.clk)
        samples.append(int(dut.bclk.value))
    runs, n = [], 1                     # lengths of the runs of equal samples
    for a, b in zip(samples, samples[1:]):
        if a == b:
            n += 1
        else:
            runs.append(n)
            n = 1
    runs = runs[1:]                     # the first run may be cut short
    assert len(runs) >= 120 and set(runs) == {2}, f"BCLK runs of MCLKs: {sorted(set(runs))}, want only 2"


@cocotb.test()
async def frm_is_64_bclks_half_high(dut):
    await start(dut)
    await RisingEdge(dut.frm)
    high = low = 0
    for _ in range(64 * 3):             # three frames, sampled as a receiver does
        await RisingEdge(dut.bclk)
        if dut.frm.value == 1:
            high += 1
        else:
            low += 1
    assert (high, low) == (96, 96), f"FRM high {high}, low {low} BCLKs in 3 frames"


@cocotb.test()
async def frm_changes_on_falling_bclk(dut):
    await start(dut)
    for _ in range(4):
        await RisingEdge(dut.frm)
        assert dut.bclk.value == 0, "FRM rose while BCLK was high"
        await FallingEdge(dut.frm)
        assert dut.bclk.value == 0, "FRM fell while BCLK was high"


@cocotb.test()
async def rate_is_48k(dut):
    await start(dut)
    await RisingEdge(dut.frm)
    t0 = cocotb.utils.get_sim_time("ns")
    for _ in range(10):
        await RisingEdge(dut.frm)
    period = (cocotb.utils.get_sim_time("ns") - t0) / 10
    rate = 1e9 / period
    assert abs(rate - 48000) < 1, f"FRM at {rate:.1f} Hz"
