#!/usr/bin/env python3
"""Check sharc_asm.py against the upstream disassembler: every 48-bit
instruction in a SHARC image is decoded to text, assembled again, and must
give the same word (or one the disassembler shows the same way: bits it
does not look at may differ).

    python tools/sharc/test_sharc_asm.py DSP_IMAGE [--show N]

DSP_IMAGE is a 2 MiB dump of the DSP image flash (Icom's code: it stays out
of the repository). The disassembler is fetched by upstream_sim.py.
"""
import argparse
import collections
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import upstream_sim            # noqa: E402
upstream_sim.tools()           # the disassembler, fetched the first time
import sharc_dis as D          # noqa: E402
import sharc_ldr as L          # noqa: E402
import sharc_asm as A          # noqa: E402


def words(image):
    """(pc, 48-bit word) of every 48-bit instruction in the image."""
    ws = L.stream_words(image)
    out = [(0x8C000 + n, w) for n, w in enumerate(L.unpack48(ws[:384]))]
    for tag, cnt, addr, pl in L.blocks(ws):
        if tag == 5:                                     # INIT_L48: 48-bit code
            out += [(addr + k, w) for k, w in enumerate(L.unpack48(pl)[:cnt])]
        elif tag == 3:                                   # INIT_L16: VISA code
            parcels = []
            for v in pl:
                parcels += [v & 0xFFFF, v >> 16]
            parcels = parcels[:cnt]
            for a, n, w, t, s in D.visa_stream(parcels, addr):
                if n == 3:
                    out.append((a, w))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--show', type=int, default=10)
    a = ap.parse_args()
    asm = A.Assembler()
    ok, same_text, bad, skipped = 0, 0, collections.Counter(), 0
    shown = 0
    seen = set()
    for pc, w in words(open(a.image, 'rb').read()):
        t, s = D.decode(w, pc)
        if t == '25a':                                   # CJUMP/RFRAME: VISA calls, not used
            continue
        if t == '?' or '?' in s or (t, s) in seen:
            skipped += t == '?' or '?' in s
            continue
        seen.add((t, s))
        try:
            v = asm.ins(s, pc)
        except A.AsmError as e:
            v = None
            err = str(e)
        if v == w:
            ok += 1
            continue
        if v is not None and D.decode(v, pc)[1] == s:
            same_text += 1
            continue
        bad[t] += 1
        if shown < a.show:
            shown += 1
            got = f'{v:012x} {D.decode(v, pc)[1]}' if v is not None else err
            print(f'{t:4} {pc:06x} {w:012x} {s}\n        -> {got}')
    print(f'distinct instructions: {ok} exact, {same_text} same text, {sum(bad.values())} wrong '
          f'{dict(bad)}; {skipped} the disassembler does not know')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
