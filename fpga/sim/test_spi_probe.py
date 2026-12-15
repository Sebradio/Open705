"""cocotb test of rtl/spi_probe.sv: words 20 and 21 as the ARM sends them
(got for a clock); an ADC read relayed to bank 2 (the data line let go
after the 16-bit instruction, MISO from it) and a write (never let go);
word 21's pulse and levels."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, RisingEdge, ReadOnly

HALF_NS = 800                           # about 600 kHz, as rf_read()


async def word(dut, w):
    await RisingEdge(dut.clk)
    dut.word.value = w
    dut.got.value = 1
    await RisingEdge(dut.clk)
    dut.got.value = 0


async def transfer(dut, bits, part_bit=None, seen=None):
    """mode 0, MSB first; returns (oe of line d, miso) sampled per bit"""
    dut.cs_n.value = 0
    await Timer(2 * HALF_NS, "ns")
    for i, b in enumerate(bits):
        dut.sdio.value = b
        dut.b2.value = (part_bit << 2) if part_bit is not None else 0
        await Timer(HALF_NS, "ns")
        dut.sck.value = 1
        await Timer(HALF_NS // 2, "ns")
        await ReadOnly()
        seen.append((int(dut.b2_oe.value) >> 2 & 1, int(dut.miso.value)))
        await Timer(HALF_NS // 2, "ns")
        dut.sck.value = 0
    await Timer(2 * HALF_NS, "ns")
    dut.cs_n.value = 1
    await Timer(4 * HALF_NS, "ns")


@cocotb.test()
async def relay(dut):
    cocotb.start_soon(Clock(dut.clk, 15.5, "ns").start())
    dut.word.value = 0
    dut.got.value = 0
    dut.cs_n.value = 1
    dut.sck.value = 0
    dut.sdio.value = 0
    dut.b2.value = 0
    await Timer(100, "ns")
    # CS to J1, SCLK to J2, data to N1, MISO from N1, 2-byte instruction
    await word(dut, 0x20023321)
    await ReadOnly()
    assert int(dut.b2_oe.value) == 0b00111
    assert int(dut.miso_oe.value) == 1
    await Timer(10, "ns")
    dut.cs_n.value = 1
    await Timer(10, "ns")
    await ReadOnly()
    assert int(dut.b2_o.value) & 1 == 1, "CS follows SCS_ADC"
    await Timer(10, "ns")

    # read 0x8001, the part answers 0x78 on N1
    seen = []
    bits = [int(c) for c in f"{0x8001:016b}"] + [0] * 8
    dut._log.info("read")
    ans = [int(c) for c in f"{0x78:08b}"]
    dut.cs_n.value = 0
    await Timer(2 * HALF_NS, "ns")
    for i, b in enumerate(bits):
        dut.sdio.value = b
        if i >= 16:
            dut.b2.value = ans[i - 16] << 2
        await Timer(HALF_NS, "ns")
        dut.sck.value = 1
        await Timer(HALF_NS // 2, "ns")
        await ReadOnly()
        seen.append((int(dut.b2_oe.value) >> 2 & 1, int(dut.miso.value)))
        await Timer(HALF_NS // 2, "ns")
        dut.sck.value = 0
    await Timer(2 * HALF_NS, "ns")
    dut.cs_n.value = 1
    await Timer(4 * HALF_NS, "ns")
    oe = [s[0] for s in seen]
    assert oe[:15] == [1] * 15, oe      # let go just after the 16th edge
    assert oe[16:] == [0] * 8, oe
    got = 0
    for s in seen[16:]:
        got = got << 1 | s[1]
    assert got == 0x78, hex(got)
    await ReadOnly()
    assert int(dut.b2_oe.value) >> 2 & 1 == 1, "driven again after the select"
    await Timer(10, "ns")

    # a write (first bit 0) keeps the data line driven throughout
    seen = []
    await transfer(dut, [int(c) for c in f"{0x001481:024b}"], seen=seen)
    assert all(s[0] == 1 for s in seen)

    # the DAC way: MISO from D9 itself
    await word(dut, 0x20016000)
    await Timer(10, "ns")
    dut.sdio.value = 1
    await Timer(10, "ns")
    await ReadOnly()
    assert int(dut.miso.value) == 1 and int(dut.b2_oe.value) == 0
    await Timer(10, "ns")


@cocotb.test()
async def lines(dut):
    cocotb.start_soon(Clock(dut.clk, 15.5, "ns").start())
    dut.word.value = 0
    dut.got.value = 0
    dut.cs_n.value = 1
    dut.sck.value = 0
    dut.sdio.value = 0
    dut.b2.value = 0
    await word(dut, 0x20000000)
    # A13 (bit 6) and E8 (bit 11): a high pulse of 64 clocks, then low
    await word(dut, 0x21030840)
    highs = 0
    for _ in range(200):
        await RisingEdge(dut.clk)
        await ReadOnly()
        assert int(dut.ln_oe.value) == 0b01000010
        highs += int(dut.ln_o.value) & 1
    assert 62 <= highs <= 66, highs
    await Timer(1, "ns")
    # bank 2's P2 held high, then let go
    await word(dut, 0x21020010)
    await ReadOnly()
    assert int(dut.b2_oe.value) == 0b10000 and int(dut.b2_o.value) >> 4 & 1 == 1
    await Timer(1, "ns")
    await word(dut, 0x21000010)
    await ReadOnly()
    assert int(dut.b2_oe.value) == 0 and int(dut.ln_oe.value) == 0
