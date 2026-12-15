"""cocotb test of rtl/sharc_boot.sv: the boot words switch it, whether
DSPCS rises after every byte or only after the word; other words do not."""
import cocotb
from cocotb.triggers import Timer

HALF_NS = 240                   # RSPI3 at 2.08 MHz


async def send(dut, word, per_byte):
    """One 32-bit word, MSB first, SPI mode 0, as RSPI3 sends it."""
    for i in range(32):
        if i == 0 or (per_byte and i % 8 == 0):
            dut.DSPCS.value = 0
            await Timer(HALF_NS, "ns")
        dut.DSPR.value = (word >> (31 - i)) & 1
        await Timer(HALF_NS, "ns")
        dut.DSPCK.value = 1
        await Timer(HALF_NS, "ns")
        dut.DSPCK.value = 0
        if i == 31 or (per_byte and i % 8 == 7):
            await Timer(HALF_NS, "ns")
            dut.DSPCS.value = 1
            await Timer(4 * HALF_NS, "ns")


async def idle(dut):
    dut.DSPCK.value = 0
    dut.DSPCS.value = 1
    dut.DSPR.value = 0
    await Timer(1, "us")
    assert dut.on.value == 0, "on at power-up"


@cocotb.test()
async def words_switch_it(dut):
    for per_byte in (True, False):
        await idle(dut)
        for w in (0x00000000, 0x01000200, 0x02000030, 0x020001A0, 0x4007BDEF):
            await send(dut, w, per_byte)
            assert dut.on.value == 0, f"{w:08x} switched it on"
        await send(dut, 0x02000090, per_byte)
        assert dut.on.value == 1, "02000090 did not switch it on"
        for w in (0xFFFFFFFF, 0x02000030, 0x00000000):
            await send(dut, w, per_byte)
            assert dut.on.value == 1, f"{w:08x} switched it off"
        await send(dut, 0x020000A0, per_byte)
        assert dut.on.value == 0, "020000A0 did not switch it off"
