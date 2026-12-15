"""cocotb test of rtl/adc_spi.sv: a read of the AD9266's chip ID as the
SHARC's rf_read() makes it (about 600 kHz, mode 0): N1 driven through the
16-bit instruction, let go for the answer, the answer on MISO; a write
keeps N1 driven; outside the select MISO is the SHARC's data line (the
DAC's answers)."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, ReadOnly

HALF_NS = 800


async def transfer(dut, bits, answer=None):
    """returns (n1_oe, miso) at each rising edge"""
    seen = []
    dut.cs_n.value = 0
    await Timer(2 * HALF_NS, "ns")
    for i, b in enumerate(bits):
        dut.sdio.value = b
        if answer is not None and i >= 16:
            dut.n1.value = answer[i - 16]
        await Timer(HALF_NS, "ns")
        dut.sck.value = 1
        await Timer(HALF_NS // 2, "ns")
        await ReadOnly()
        seen.append((int(dut.n1_oe.value), int(dut.miso.value)))
        await Timer(HALF_NS // 2, "ns")
        dut.sck.value = 0
    await Timer(2 * HALF_NS, "ns")
    dut.cs_n.value = 1
    await Timer(4 * HALF_NS, "ns")
    return seen


@cocotb.test()
async def read_write(dut):
    cocotb.start_soon(Clock(dut.clk, 15.5, "ns").start())
    dut.cs_n.value = 1
    dut.sck.value = 0
    dut.sdio.value = 0
    dut.n1.value = 0
    await Timer(200, "ns")

    ans = [int(c) for c in f"{0x78:08b}"]
    seen = await transfer(dut, [int(c) for c in f"{0x8001:016b}"] + [0] * 8, ans)
    oe = [s[0] for s in seen]
    assert oe[:15] == [1] * 15, oe          # let go just after the 16th edge
    assert oe[16:] == [0] * 8, oe
    got = 0
    for s in seen[16:]:
        got = got << 1 | s[1]
    assert got == 0x78, hex(got)
    await ReadOnly()
    assert int(dut.n1_oe.value) == 1, "driven again after the select"
    await Timer(1, "ns")

    seen = await transfer(dut, [int(c) for c in f"{0x001481:024b}"])
    assert all(s[0] == 1 for s in seen), "a write keeps N1 driven"

    for v in (0, 1):                        # outside: MISO is the data line
        dut.sdio.value = v
        await Timer(10, "ns")
        await ReadOnly()
        assert int(dut.miso.value) == v
        await Timer(1, "ns")
