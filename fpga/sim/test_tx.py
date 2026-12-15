"""cocotb test of rtl/tx.sv (with cic_interp.sv and tx_mix.sv): the SHARC's
48 kHz I/Q up to the frequency, as 12-bit offset binary for the DAC.
- a constant z: a clean carrier at the frequency, |z| x 0.742 of full scale;
- z = e^(+j 2 pi 3 kHz t), sent as the SHARC sends it (slot 1 = -Im z):
  out at f + 3 kHz, the other side far down;
- mid-scale while the transmit bit is off, when the frames stop (the
  watchdog), and from 25 MHz up."""
import math

import cocotb
import numpy as np
from cocotb.clock import Clock
from cocotb.triggers import RisingEdge, FallingEdge, ReadOnly

FS = 64.512e6
R = 1344
GAIN = R**4 / 2**42          # cic_interp.sv's: 0.742


def droop(fa):
    """the CIC's response at fa Hz from the carrier (sinc^5 at 48 kHz)"""
    x = math.pi * fa / 48000
    return (math.sin(x) / x) ** 5


def word(v):
    """a float in -1 .. 1 as the SHARC's 32-bit slot"""
    return int(round(max(-1.0, min(1.0 - 2**-31, v)) * 2**31)) & 0xFFFFFFFF


async def run(dut, z, n, inc, on=1, frames=True, skip=12 * R):
    """z(k): the k-th frame's complex sample; n codes after skip clocks"""
    cocotb.start_soon(Clock(dut.clk, 15.5, unit="ns").start())
    dut.inc.value = inc
    dut.on.value = on
    dut.vu_ok.value = 0
    dut.fix_step.value = 0
    dut.fix_iq.value = 0
    dut.tog.value = 0
    out = []
    tog = 0
    for c in range(skip + n):
        await FallingEdge(dut.clk)
        if c % R == 0 and (frames or c < skip // 2):
            v = z(c // R)
            dut.slot0.value = word(v.real)
            dut.slot1.value = word(-v.imag)
            tog ^= 1
            dut.tog.value = tog
        await ReadOnly()
        if c >= skip:
            out.append(int(dut.code.value))
    return np.array(out, dtype=float) - 2048


def inc_of(hz):
    return int(round(hz * 2**32 / FS)) & 0xFFFFFFFF


def level(x, hz):
    """the amplitude of the tone at hz in x"""
    t = np.arange(len(x)) / FS
    return 2 * abs(np.sum(x * np.exp(-2j * math.pi * hz * t))) / len(x)


@cocotb.test()
async def carrier(dut):
    f = 1.008e6                                 # FS / 64: a whole number of cycles
    x = await run(dut, lambda k: 0.5 + 0j, 64 * 64, inc_of(f))
    a = level(x, f)
    assert abs(a - 0.5 * GAIN * 2048) < 2, a
    spec = np.abs(np.fft.rfft(x)) / len(x) * 2
    k = int(round(f / FS * len(x)))
    others = spec.copy()
    others[k] = 0
    others[0] = 0               # DC: the 12 bits' truncation, -0.5 LSB; not RF
    j = int(others.argmax())
    spur = max(others[j], 1e-9)
    assert 20 * math.log10(spur / a) < -60, (20 * math.log10(spur / a), j, k)


@cocotb.test()
async def upper_sideband(dut):
    f, fa = 7.2e6, 3000.0
    x = await run(dut, lambda k: 0.5 * complex(math.cos(2 * math.pi * fa * k / 48000),
                                               math.sin(2 * math.pi * fa * k / 48000)),
                  4 * 21504, inc_of(f))             # four cycles of 3 kHz
    up, down = level(x, f + fa), level(x, f - fa)
    assert abs(up - 0.5 * GAIN * droop(fa) * 2048) < 3, up
    assert 20 * math.log10(down / up) < -50, (up, down)


@cocotb.test()
async def off_when_not_transmitting(dut):
    x = await run(dut, lambda k: 0.5 + 0j, 2000, inc_of(7.2e6), on=0)
    assert not x.any()


@cocotb.test()
async def off_above_25_mhz(dut):
    x = await run(dut, lambda k: 0.5 + 0j, 2000, inc_of(25.67e6))
    assert not x.any()


@cocotb.test()
async def watchdog(dut):
    # frames stop half-way through skip; 2^16 clocks later the DAC is quiet
    x = await run(dut, lambda k: 0.5 + 0j, 2000, inc_of(7.2e6), frames=False, skip=2**17 + 2 * R)
    assert not x.any()
