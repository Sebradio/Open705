#!/usr/bin/env python3
"""Build DSPPROG.BIN for our own SHARC program, from sources for
sharc_asm.py and C programs linked by the SHARC toolchain.

    python tools/sharc/sharc_boot.py OUT.BIN kernel.s program.s [...]
    python tools/sharc/sharc_boot.py OUT.BIN kernel.s program.dump

A .dump is a program linked with `sharc-cc -mADSP21478` (
github.com/va3bpf/sharc-toolchain), as `runtime/tools/coff21k.py dump PROG.exe` prints
it: "ADDR i VALUE" instructions, "ADDR d VALUE" data words, "ADDR s NAME"
symbols. Its entry is ___sharc_entry (the runtime's crt0); with .s sources
only, the entry is the label main.

The ARM streams DSPPROG.BIN into the SHARC as the image flash holds the
stock program at 0x040008 (docs/ic705/DSP_BOOT.md, step 4): 32-bit words,
little-endian, every byte bit-reversed. The SHARC's SPI slave boot loads the
first 384 words, the 256 instructions at 0x8C000..0x8C0FF, and runs them
from 0x8C004. Those are our kernel (src/dsp/kernel.s). It reads the rest as
blocks:

    destination  count  count words      (destination: a normal-word address)
    destination  0x80000000 + n          (n zero words)
    ...
    entry        0                       (the program's start: jump there)

48-bit instructions travel as normal words: two instructions at IW
addresses a, a+1 (a - 0x8C000 even) are the three words at NW
0x92000 + 3 (a - 0x8C000) / 2 (the 2147x's block 0 layout, as the upstream
simulator models it).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sharc_asm as A          # noqa: E402

KERNEL_IW, KERNEL_N = 0x8C000, 256
BLOCK0_IW, BLOCK0_NW = 0x8C000, 0x92000
ZERO_RUN = 16                   # zero data runs this long become zero fills
ZERO_FILL = 0x80000000
MAX_BLOCK = 16384               # words a block at most (kernel.s: the DMA count)
REV = bytes(int(f'{b:08b}'[::-1], 2) for b in range(256))


def pack48(ins):
    """Normal words for an even number of 48-bit instructions."""
    out = []
    for x, y in zip(ins[0::2], ins[1::2]):
        out += [x & 0xFFFFFFFF, (x >> 32) | (y & 0xFFFF) << 16, y >> 16]
    return out


def build(records, entry):
    """The stream's words for assembled records: the kernel, the blocks,
    the end."""
    code = {a: v for a, k, v, n in records if k == 'i'}
    kernel = [code.get(KERNEL_IW + k, 0) for k in range(KERNEL_N)]
    rest = [r for r in records if not (r[1] == 'i' and KERNEL_IW <= r[0] < KERNEL_IW + KERNEL_N)]
    return pack48(kernel) + blocks(rest) + [entry, 0]


def blocks(records):
    """The block words (no kernel, no end) that load assembled records:
    [destination, count, words...] and zero fills."""
    code = {a: v for a, k, v, n in records if k == 'i'}
    data = {a: v for a, k, v, n in records if k == 'd'}
    # The kernel sets IMDW0: block 0's data accesses are 48 bits wide, so
    # a 32-bit word loaded there lands elsewhere and clears code.
    bad = [a for a in data if BLOCK0_NW <= a < BLOCK0_NW + 0x8000]
    if bad:
        raise SystemExit('data in block 0 at NW 0x%X: move it to block 1'
                         ' (see ic705.ach)' % min(bad))
    words, out = [], []
    # code: runs of instruction addresses, each from an even offset
    addrs = sorted(code)
    i = 0
    while i < len(addrs):
        start = addrs[i] - ((addrs[i] - BLOCK0_IW) & 1)
        end = start
        while i < len(addrs) and addrs[i] <= end + 1:
            end = max(end, addrs[i])
            i += 1
        if (end - start) % 2 == 0:
            end += 1
        ins = [code.get(a, 0) for a in range(start, end + 1)]
        nw = BLOCK0_NW + 3 * (start - BLOCK0_IW) // 2
        out.append((nw, pack48(ins)))
    # data: runs of normal-word addresses, long zero stretches as fills
    addrs = sorted(data)
    i = 0
    while i < len(addrs):
        start = end = addrs[i]
        while i < len(addrs) and addrs[i] <= end + 1:
            end = addrs[i]
            i += 1
        out += split_zeros(start, [data[a] for a in range(start, end + 1)])
    for dest, ws in out:
        if isinstance(ws, int):
            words += [dest, ZERO_FILL + ws]
            continue
        # at most MAX_BLOCK words a block (a DMA count is 16 bits; the
        # kernel reads by the core now, but keeps the limit)
        for k in range(0, len(ws), MAX_BLOCK):
            part = ws[k:k + MAX_BLOCK]
            words += [dest + k, len(part)] + part
    return words


def split_zeros(start, ws):
    """Blocks for data words ws at start: (dest, words) for data, and
    (dest, n) for each run of at least ZERO_RUN zeros."""
    out, seg, k, n = [], 0, 0, len(ws)     # seg: where pending data starts
    while k < n:
        if ws[k]:
            k += 1
            continue
        z = k
        while z < n and ws[z] == 0:
            z += 1
        if z - k >= ZERO_RUN:
            if seg < k:
                out.append((start + seg, ws[seg:k]))
            out.append((start + k, z - k))
            seg = z
        k = z
    if seg < n:
        out.append((start + seg, ws[seg:]))
    return out


def read_dump(path):
    """Records and symbols from a coff21k.py dump."""
    records, syms = [], {}
    for line in open(path):
        f = line.split()
        if len(f) != 3:
            continue
        a = int(f[0], 16)
        if f[1] == 's':
            syms[f[2]] = a
        else:
            records.append((a, f[1], int(f[2], 16), None))
    return records, syms


def encode(words):
    raw = b''.join(w.to_bytes(4, 'little') for w in words)
    return bytes(REV[b] for b in raw)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    src, records, syms = '', [], {}
    for f in sys.argv[2:]:
        if f.endswith('.dump'):
            r, s = read_dump(f)
            records += r
            syms.update(s)
        else:
            src += open(f).read() + '\n'
    asm = A.Assembler()
    records = asm.assemble(src) + records
    syms.update(asm.sym)
    entry = syms.get('___sharc_entry', syms.get('main'))
    if entry is None:
        sys.exit('no entry: neither ___sharc_entry (a .dump) nor a "main:" label')
    seen = {}
    for a, k, v, n in records:
        if (a, k) in seen and seen[a, k] != v:
            sys.exit(f'{a:#x} ({k}) given twice: the kernel and the program overlap?')
        seen[a, k] = v
    words = build(records, entry)
    open(sys.argv[1], 'wb').write(encode(words))
    n = sum(1 for r in records if r[1] == 'i')
    print(f'{sys.argv[1]}: {len(words) * 4} bytes, {n} instructions, entry {entry:#x}')


if __name__ == '__main__':
    main()
