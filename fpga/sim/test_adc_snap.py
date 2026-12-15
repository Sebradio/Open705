"""cocotb test of rtl/adc_snap.sv (adc_in.sv, snapshot.sv): the testbench
plays the AD9266, a 16-bit counter on the eight lines, its high byte in
the DCO's high half and its low byte in the low half, and reads the first
snapshot off DFR_RXIF as the SHARC's SPORT would. sim/altpll.sv passes
the DCO through without pll_dco.sv's 90 degrees, so here the clock that
takes the data is the DCO itself, and the data move a quarter period
earlier instead: each half is steady around the edge that takes it, as
it is around the shifted clock's edges on the radio."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import Timer, RisingEdge, ClockCycles

from test_patterns import receive

MCLK_NS = 81.380
DCO_PS = 15500                          # 64.516 MHz, near enough
LINES = ["X_R3", "X_T3", "X_R5", "X_T5", "X_R6", "X_T6", "X_R7", "X_T7"]


def put(dut, byte):
    for i, name in enumerate(LINES):
        getattr(dut, name).value = (byte >> i) & 1


async def adc(dut):
    """the DCO, and a counter's halves, each steady from a quarter period
    before the edge that takes it to a quarter after"""
    n = 0
    q = DCO_PS // 4
    while True:
        put(dut, n >> 8)                # the high byte, for the rising edge
        await Timer(q, "ps")
        dut.X_T8.value = 1
        await Timer(q, "ps")
        put(dut, n & 0xFF)              # the low byte, for the falling edge
        await Timer(q, "ps")
        dut.X_T8.value = 0
        await Timer(q, "ps")
        n = (n + 1) & 0xFFFF


@cocotb.test()
async def snapshot_is_samples_in_a_row(dut):
    for s in ("DSPCK", "DSPR", "RBT_CK", "RBT_CS", "RBT_DI"):
        getattr(dut, s).value = 0
    dut.DSPCS.value = 1
    put(dut, 0)
    cocotb.start_soon(Clock(dut.X_T9, MCLK_NS, unit="ns").start())
    cocotb.start_soon(adc(dut))
    await ClockCycles(dut.MCLK, 300)
    # the first burst: 8 frames filling, 8 holding, then the samples
    got = await receive(dut, "DFR_RXIF", 30)
    words = [w for pair in got for w in pair]
    start = next(i for i, w in enumerate(words) if w >> 24 == 0x5A)
    burst = words[start:]
    assert len(burst) >= 16, [hex(w) for w in words]
    assert all(w >> 24 == 0x5B for w in burst[1:]), [hex(w) for w in burst[:8]]
    assert all(w & 0xFF == 0 for w in burst)
    samples = [(w >> 8) & 0xFFFF for w in burst]
    steps = [(b - a) & 0xFFFF for a, b in zip(samples, samples[1:])]
    assert set(steps) == {1}, f"not in a row: {[hex(s) for s in samples[:8]]}"
    assert dut.DFR_WFM.value == 0 and dut.DFR_SCIF.value == 0
