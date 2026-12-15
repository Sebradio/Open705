"""cocotb test of rtl/patterns.sv (and sport_out.sv, sine_1k.sv in it):
the three data lines, read as the SHARC's SPORTs read them (I2S: the bit
taken as BCLK rises, the slot's MSB one BCLK after FRM changes, slot 0
while FRM is low). sim/altpll.sv passes X_T9 through, so X_T9 is driven at
MCLK's 12.288 MHz."""
import math

import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, ClockCycles

MCLK_NS = 81.380


async def receive(dut, line, frames):
    """[(slot0, slot1)] of whole frames on @line, as an I2S receiver."""
    samples = []                        # (FRM, bit) at each rising BCLK
    for _ in range(64 * (frames + 2)):
        await RisingEdge(dut.BCLK)
        samples.append((int(dut.FRM.value), int(getattr(dut, line).value)))
    words = []                          # (slot, word) from each FRM change
    for i in range(1, len(samples) - 32):
        if samples[i][0] != samples[i - 1][0]:
            w = 0
            for _, b in samples[i + 1:i + 33]:
                w = w << 1 | b
            words.append((0 if samples[i][0] == 0 else 1, w))
    while words and words[0][0] != 0:   # start at a slot 0
        words.pop(0)
    return [(words[k][1], words[k + 1][1]) for k in range(0, len(words) - 1, 2)]


async def start(dut):
    for s in ("DSPCK", "DSPR", "RBT_CK", "RBT_CS", "RBT_DI"):
        getattr(dut, s).value = 0
    dut.DSPCS.value = 1
    cocotb.start_soon(Clock(dut.X_T9, MCLK_NS, unit="ns").start())
    await ClockCycles(dut.MCLK, 300)


@cocotb.test()
async def rxif_count_and_id(dut):
    await start(dut)
    got = await receive(dut, "DFR_RXIF", 6)
    assert len(got) >= 5, got
    for s0, s1 in got:
        assert s1 == 0x4C530500, f"slot 1 {s1:08x}"
        assert s0 & 0xFF == 0, f"slot 0 {s0:08x}: low byte"
    counts = [s0 >> 8 for s0, _ in got]
    assert all(b == a + 1 for a, b in zip(counts, counts[1:])), [hex(c) for c in counts]


@cocotb.test()
async def wfm_is_the_sine(dut):
    await start(dut)
    got = await receive(dut, "DFR_WFM", 60)
    vals = []
    for s0, s1 in got:
        assert s1 == 0 and s0 & 0xFF == 0, f"{s0:08x} {s1:08x}"
        v = s0 >> 8
        vals.append(v - (1 << 24) if v & 0x800000 else v)
    # 48 samples a period: the table's values, in order, somewhere along it
    table = [round(0x200000 * math.sin(2 * math.pi * k / 48)) for k in range(48)]
    k0 = table.index(vals[0]) if vals[0] in table else None
    assert k0 is not None, f"{vals[0]:#x} not a table value"
    # a value appears twice a period (sin(x) = sin(pi - x)): find the phase
    for k in [k for k in range(48) if table[k] == vals[0]]:
        if all(table[(k + i) % 48] == v for i, v in enumerate(vals)):
            break
    else:
        raise AssertionError(f"not the 1 kHz table: {vals[:8]}")


@cocotb.test()
async def scif_count_and_complement(dut):
    await start(dut)
    got = await receive(dut, "DFR_SCIF", 4)
    assert len(got) >= 3
    for s0, s1 in got:
        assert s1 >> 8 == (~(s0 >> 8)) & 0xFFFFFF, f"{s0:08x} {s1:08x}"
