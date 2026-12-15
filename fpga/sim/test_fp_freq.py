"""cocotb test of rtl/fp_freq.sv: the testbench plays the sub-CPU's
USART1 (synchronous, about 2 MHz, each byte LSB first, the bytes
big-endian, FP_STB raised after the last bit) and checks the NCO's step
against fpga/model/ddc.py."""
import sys
from pathlib import Path

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, ClockCycles

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "model"))
import ddc  # noqa: E402

ACLK_NS = 15.5                          # the ADC's clock, near enough
HALF_NS = 250                           # FP_CLK: 2 MHz


async def send_hz(dut, hz):
    """the four bytes of @hz as the sub-CPU sends them, then FP_STB"""
    for byte in hz.to_bytes(4, "big"):
        for b in range(8):              # LSB first; the bit stands around the rising edge
            dut.FP_TXD.value = (byte >> b) & 1
            await Timer(HALF_NS, "ns")
            dut.FP_CLK.value = 1
            await Timer(HALF_NS, "ns")
            dut.FP_CLK.value = 0
        await Timer(2 * HALF_NS, "ns")  # the stop and start bits: no clock
    await Timer(1000, "ns")
    dut.FP_STB.value = 1
    await Timer(2000, "ns")
    dut.FP_STB.value = 0
    await Timer(1000, "ns")


async def idle(dut):
    dut.FP_CLK.value = 0
    dut.FP_TXD.value = 1
    dut.FP_STB.value = 0


@cocotb.test()
async def step_follows_each_word(dut):
    await idle(dut)
    cocotb.start_soon(Clock(dut.clk, ACLK_NS, unit="ns").start())
    await ClockCycles(dut.clk, 10)
    assert int(dut.inc.value) == 0
    for hz in (14_104_810, 7_074_000, 1, 25_170_192 + 999_999, 0, 32_256_000):
        await send_hz(dut, hz)
        await ClockCycles(dut.clk, 4)
        assert int(dut.inc.value) == ddc.inc_of(hz) % (1 << 32), (hz, int(dut.inc.value))
        # the step is the frequency to well under 0.1 Hz
        assert abs(int(dut.inc.value) * ddc.FS / 2**32 - hz) < 0.02


@cocotb.test()
async def no_strobe_no_change(dut):
    await idle(dut)
    cocotb.start_soon(Clock(dut.clk, ACLK_NS, unit="ns").start())
    await send_hz(dut, 3_573_000)
    before = int(dut.inc.value)
    for byte in (0x01, 0x02, 0x03, 0x04):       # bits without FP_STB
        for b in range(8):
            dut.FP_TXD.value = (byte >> b) & 1
            await Timer(HALF_NS, "ns")
            dut.FP_CLK.value = 1
            await Timer(HALF_NS, "ns")
            dut.FP_CLK.value = 0
    await ClockCycles(dut.clk, 10)
    assert int(dut.inc.value) == before
