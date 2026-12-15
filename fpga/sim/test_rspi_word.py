"""cocotb test of rtl/rspi_word.sv: the testbench plays the ARM's RSPI3
(mode 0, MSB first, about 2 MHz, DSPCS up after each byte and for 50 us
after each word, src/drivers/dsp.c) and wants each word once; a word cut
short is dropped and the next one is whole again."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, RisingEdge, ReadOnly, First

HALF_NS = 240                           # 2.08 MHz


async def send_byte(dut, b, bits=8):
    dut.DSPCS.value = 0
    await Timer(HALF_NS, "ns")
    for k in range(7, 7 - bits, -1):
        dut.DSPR.value = (b >> k) & 1
        await Timer(HALF_NS, "ns")
        dut.DSPCK.value = 1
        await Timer(HALF_NS, "ns")
        dut.DSPCK.value = 0
    await Timer(HALF_NS, "ns")
    dut.DSPCS.value = 1
    await Timer(2 * HALF_NS, "ns")


async def send_word(dut, w):
    for k in (24, 16, 8, 0):
        await send_byte(dut, (w >> k) & 0xFF)
    await Timer(50, "us")


async def idle(dut):
    dut.DSPCK.value = 0
    dut.DSPR.value = 0
    dut.DSPCS.value = 1


async def collect(dut, out):
    while True:
        await RisingEdge(dut.clk)
        await ReadOnly()
        if int(dut.got.value):
            out.append(int(dut.word.value))


@cocotb.test()
async def words_come_whole(dut):
    await idle(dut)
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    got = []
    cocotb.start_soon(collect(dut, got))
    await Timer(20, "us")
    words = [0x16D738EA, 0x80000000, 0x18220033, 0x1700F000, 0x13022AF8]
    for w in words[:2]:
        await send_word(dut, w)
    await send_byte(dut, 0xAB, 5)       # a byte cut short, then a pause
    await Timer(50, "us")
    for w in words[2:]:
        await send_word(dut, w)
    assert got == words, [hex(w) for w in got]
