"""cocotb test of rtl/listen.sv: edge counts read out the way the ARM does it
(src/drivers/fpga_test.c): DSPCS low, a load clock with DSPR high, then a
clock per bit with FRM sampled before each."""
import cocotb
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, Timer

ID = 0x4C530002
# channel order of listen.sv: hidden pins, then the front-unit lines
CHANNELS = ["X_J1", "X_J2", "X_N1", "X_P1", "X_P2",
            "X_R3", "X_T3", "X_R5", "X_T5", "X_R6", "X_T6", "X_R7", "X_T7", "X_T8",
            "X_R11", "X_T11", "X_R12", "X_T12", "X_R13", "X_T13", "X_T14", "X_T15", "X_T9",
            "X_N15", "X_N16", "X_P16", "X_R16",
            "FP_CLK", "FP_STB", "FP_TXD"]
N = len(CHANNELS)
HALF_BIT_NS = 50                        # the ARM's GPIO pace, roughly


def gray_to_bin(g):
    b = 0
    while g:
        b ^= g
        g >>= 1
    return b


async def clock_pulse(dut):
    dut.DSPCK.value = 1
    await Timer(HALF_BIT_NS, unit="ns")
    dut.DSPCK.value = 0
    await Timer(HALF_BIT_NS, unit="ns")


async def read_out(dut, seen=None):
    """One read-out: the words the FPGA sends, as the ARM gets them; and
    the edges @seen counted when they were loaded."""
    dut.DSPCS.value = 0
    dut.DSPR.value = 1
    await Timer(HALF_BIT_NS, unit="ns")
    at_load = {k: v[0] for k, v in (seen or {}).items()}
    await clock_pulse(dut)              # the load
    dut.DSPR.value = 0
    words = []
    for _ in range(N + 3):
        w = 0
        for b in range(32):             # LSB first
            w |= int(dut.FRM.value) << b
            await clock_pulse(dut)
        words.append(w)
    dut.DSPCS.value = 1
    await Timer(HALF_BIT_NS, unit="ns")
    return words, at_load


def level(words, i):
    return words[2 + N] >> i & 1


async def start(dut):
    for name in CHANNELS:
        getattr(dut, name).value = 0
    dut.DSPCS.value = 1
    dut.DSPR.value = 0
    dut.DSPCK.value = 0
    await Timer(10, unit="ns")


async def count_edges(sig, box):
    while True:
        await RisingEdge(sig)
        box[0] += 1


@cocotb.test()
async def header_and_idle(dut):
    """Nothing toggling: ID, N, all counts 0, all levels 0; FRM low when idle."""
    await start(dut)
    assert int(dut.FRM.value) == 0
    w, _ = await read_out(dut)
    assert w[0] == ID, f"ID {w[0]:08x}"
    assert w[1] == N
    assert all(gray_to_bin(x) == 0 for x in w[2:2 + N]), [hex(x) for x in w[2:2 + N]]
    assert w[2 + N] == 0
    assert int(dut.FRM.value) == 0


@cocotb.test()
async def counts_and_levels(dut):
    """Clocks on some pins: each count matches the edges seen at the load,
    within a few (the count is halved and one behind); the counts go on
    between read-outs; a pin held high shows in the levels word."""
    await start(dut)
    clocks = {"X_T8": 4.0, "X_J1": 33.0, "X_T9": 7.0, "FP_CLK": 1000.0}  # periods, ns
    seen = {}
    for name, period in clocks.items():
        sig = getattr(dut, name)
        seen[name] = [0]
        cocotb.start_soon(count_edges(sig, seen[name]))
        cocotb.start_soon(Clock(sig, period, unit="ns").start())
    dut.X_N15.value = 1                 # one edge, then high
    await Timer(20_000, unit="ns")

    first, _ = await read_out(dut, seen)
    await Timer(30_000, unit="ns")
    second, at_load = await read_out(dut, seen)

    # edges: twice the count (edge_counter.sv halves the signal first)
    c1 = [2 * gray_to_bin(x) for x in first[2:2 + N]]
    c2 = [2 * gray_to_bin(x) for x in second[2:2 + N]]
    for i, name in enumerate(CHANNELS):
        if name in clocks:
            assert c1[i] > 0 and c2[i] > c1[i], f"{name}: {c1[i]} then {c2[i]}"
            # the load is HALF_BIT_NS after at_load was taken
            slack = 4 + int(HALF_BIT_NS / clocks[name])
            assert abs(c2[i] - at_load[name]) <= slack, \
                f"{name}: {c2[i]} counted, {at_load[name]} seen"
        else:                           # X_N15 too: one edge is not yet a count
            assert c1[i] == 0 and c2[i] == 0, f"{name}: {c1[i]}, {c2[i]}"
    assert level(second, CHANNELS.index("X_N15"))
    for i, name in enumerate(CHANNELS):
        if name not in clocks and name != "X_N15":
            assert not level(second, i), name
    i = CHANNELS.index("X_T8")
    dut._log.info("X_T8: %d edges between read-outs", c2[i] - c1[i])
