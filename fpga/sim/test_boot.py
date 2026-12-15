"""cocotb test of rtl/boot.sv's wiring: while the switch is on, the flash's
three lines reach the SHARC's. The switch itself: test_sharc_boot.py; the
clocks: test_clocks.py. (Verilator has no high impedance at the top's
pins, so "let go" is checked by the switch's state, not by 'z'.)"""
import cocotb
from cocotb.triggers import Timer

from test_sharc_boot import send


@cocotb.test()
async def flash_reaches_the_sharc(dut):
    dut.X_T9.value = 0
    dut.DSPCK.value = 0
    dut.DSPCS.value = 1
    dut.DSPR.value = 0
    dut.RBT_CK.value = 0
    dut.RBT_CS.value = 1
    dut.RBT_DI.value = 0
    await Timer(1, "us")
    await send(dut, 0x02000090, True)
    assert dut.sw.on.value == 1
    for ck, cs, di in ((1, 0, 0), (0, 0, 1), (1, 1, 1), (0, 1, 0)):
        dut.RBT_CK.value, dut.RBT_CS.value, dut.RBT_DI.value = ck, cs, di
        await Timer(10, "ns")
        got = (int(dut.RBT_CK_IF.value), int(dut.RBT_CS_IF.value), int(dut.RBT_DO_IF.value))
        assert got == (ck, cs, di), f"flash {ck, cs, di}, SHARC {got}"
    await send(dut, 0x020000A0, True)
    assert dut.sw.on.value == 0
