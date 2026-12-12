#!/usr/bin/env python3
"""Boot a C program for the ADSP-21478 in the upstream SHARC simulator,
behind our kernel, and print what it writes.

    python tools/sharc/test_c_boot.py PROG.dump [EXPECTED.txt]

PROG.dump: a program linked with `sharc-cc -mADSP21478` (
github.com/va3bpf/sharc-toolchain), dumped with `runtime/tools/coff21k.py dump`.

The stream is built as sharc_boot.py builds DSPPROG.BIN (src/dsp/kernel.s
and the program) and fed in the way test_dsp_boot.py feeds it. The
toolchain's runtime writes stdout one character a word to __sharc_log
(wrapping) and the status of exit() to __sharc_exit_status, then idles;
the simulator stops at that IDLE. With EXPECTED.txt (the same program's
output from a host build, as the toolchain's tests/run.sh makes it) the
output must match it; the exit code says whether it did.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import sharc_asm as A            # noqa: E402
import sharc_boot as B           # noqa: E402
import test_dsp_boot as T        # noqa: E402  (the simulator and its SPI DMA)

S = T.S
STEPS = 200_000_000
Sharc = T.Sharc


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    records, syms = B.read_dump(sys.argv[1])
    asm = A.Assembler()
    kernel = asm.assemble(open(os.path.join(HERE, '..', '..', 'src', 'dsp', 'kernel.s')).read())
    words = B.build(kernel + records, syms['___sharc_entry'])

    sim = Sharc()
    for k, w in enumerate(words[:384]):                 # the boot ROM
        sim.p_set(2 * (0x92000 + k), w & 0xFFFF)
        sim.p_set(2 * (0x92000 + k) + 1, w >> 16)
    sim.goto(0x8C004)
    spi = T.SpiDma(words)
    sim.iop[0x1000] = spi

    # every character the program stores into __sharc_log, in order (not
    # the kernel's zero fill: watch from the entry on)
    log, out = syms['___sharc_log'], []
    wr = sim.wr

    def watch(a, v):
        if log <= a < log + 1024:
            out.append(v & 0xFFFFFFFF)
        return wr(a, v)

    why = 'step limit'
    try:
        for _ in range(STEPS):
            sim.step()
            if sim.pc == syms['___sharc_entry']:
                sim.wr = watch
                break
        for _ in range(STEPS):
            sim.step()
    except S.Halt as e:
        why = str(e)
    text = ''.join(chr(c) if c < 0x110000 else '?' for c in out)
    status = S.s32(sim.rd(syms['___sharc_exit_status']))
    sys.stdout.write(text)
    print(f'-- {len(words) * 4} stream bytes, {sim.cycles} cycles, stopped: {why} '
          f'at {sim.pc:#x}, exit status {status}', file=sys.stderr)
    ok = why.startswith('IDLE') and status == 0
    if len(sys.argv) > 2:
        want = open(sys.argv[2]).read()
        same = want == text
        if not same:
            w, g = want.splitlines(), text.splitlines()
            bad = [(a, b) for a, b in zip(w, g) if a != b][:5]
            print(f'-- differs from {sys.argv[2]}: {len(w)} lines wanted, {len(g)} got; '
                  f'first: {bad}', file=sys.stderr)
        ok &= same
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
