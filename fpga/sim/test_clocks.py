"""cocotb test of rtl/clocks.sv: the PLL's output reaches MCLK and the
dividers. sim/altpll.sv passes its input through, so X_T9 is driven at
MCLK's 12.288 MHz here; the 4/21 itself is Quartus's to make, and the
radio's "fpga frm" checks it. audio_clocks.sv has its own test."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, ClockCycles

MCLK_NS = 81.380                # 12.288 MHz


@cocotb.test()
async def frm_is_mclk_over_256(dut):
    cocotb.start_soon(Clock(dut.X_T9, MCLK_NS, unit="ns").start())
    await ClockCycles(dut.MCLK, 4)
    await RisingEdge(dut.FRM)
    t0 = cocotb.utils.get_sim_time("ns")
    for _ in range(10):
        await RisingEdge(dut.FRM)
    period = (cocotb.utils.get_sim_time("ns") - t0) / 10
    assert abs(1e9 / period - 48000) < 50, f"FRM at {1e9 / period:.1f} Hz"
