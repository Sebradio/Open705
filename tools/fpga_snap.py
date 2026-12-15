#!/usr/bin/env python3
r"""Raw ADC samples from our FPGA design fpga/rtl/adc_snap.sv (docs/fpga/PLAN.md,
step 7), through the radio's console hub (tools/ic705_hub.py serve).

The radio first runs adc_snap.sv with our SHARC program:
    fpga try        (FPGATEST.BIN = fpga\build\adc_snap\FPGA.BIN)
    fpga sharc

    python tools\fpga_snap.py grab [FILE]       one burst, 4096 raw words, to FILE
                                                (build\fpga_snap.txt)
    python tools\fpga_snap.py order [FILE..]    the bit order, from bursts of a
                                                strong signal; writes the map
    python tools\fpga_snap.py spectrum [FILE]   0..32.256 MHz from a burst (a new one
                                                without FILE): a PNG and the peaks

A raw word is adc_in.sv's: bits 15..8 the eight lines in the DCO's high
half, 7..0 in its low half, line i (R3 T3 R5 T5 R6 T6 R7 T7) as bit i of
each half.

What is known of the AD9266 (its datasheet): a sample goes out in two
halves, the odd bits first (D1, D3 .. D15 on lines D1_D0 .. D15_D14), then
the even bits (D0 .. D14) on the same lines. So each line carries one pair
of bits, 2j+1 and 2j. What is not known:
- which line carries which pair: 8! ways;
- whether a sample's odd half is our high half (and its even half the low
  half of the same raw word), or our low half (and its even half the next
  word's high half);
- offset binary (its power-up format) or two's complement.
"order" tries them all (80 640 bit orders, both formats) on bursts with a
strong signal and keeps the one whose spectrum stands out most from its
noise: a wrong order turns the signal into broadband rubbish. The map
(build\fpga_snap_map.json) is what "spectrum" uses."""
import itertools
import json
import os
import sys
import urllib.request

import numpy as np

HUB = "http://127.0.0.1:" + os.environ.get("IC705_HUB_HTTP", "8766")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, "build")
MAP = os.path.join(BUILD, "fpga_snap_map.json")
SNAP = os.path.join(BUILD, "fpga_snap.txt")
FS = 64.512e6                           # the ADC's rate


def console(line, wait=15):
    req = urllib.request.Request(HUB + "/api/cmd",
                                 data=json.dumps({"cmd": line, "wait": wait, "src": "claude"}).encode(),
                                 headers={"Content-Type": "application/json"})
    r = json.loads(urllib.request.urlopen(req, timeout=wait + 5).read())
    if not r.get("ok") or not r.get("done"):
        sys.exit(f"{line}: {r.get('error') or 'no prompt'}\n{r.get('output', '')}")
    return r["output"]


def grab():
    """one burst: 4096 raw words"""
    out = console("fpga snap")
    lines = out.splitlines()
    try:
        start = next(i for i, l in enumerate(lines) if l.startswith("snap "))
    except StopIteration:
        sys.exit("no burst:\n" + out)
    words = [int(t, 16) for l in lines[start + 1:] for t in l.split() if len(t) == 4]
    if len(words) < 4096:
        sys.exit(f"only {len(words)} words:\n{out[:2000]}")
    return np.array(words[:4096], dtype=np.int64)


def load(path):
    return np.array([int(t, 16) for t in open(path).read().split()], dtype=np.int64)


def save(raw, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        for i in range(0, len(raw), 16):
            f.write(" ".join(f"{w:04x}" for w in raw[i:i + 16]) + "\n")


def halves(raw, odd):
    """(odd, even) half of each sample, 8 bits each, line i as bit i"""
    hi, lo = raw >> 8 & 0xFF, raw & 0xFF
    if odd == "hi":
        return hi, lo
    return lo[:-1], hi[1:]              # odd in a low half, even in the next high half


def pairs(raw, odd):
    """the 2-bit value each line carries in each sample: (8, N)"""
    o, e = halves(raw, odd)
    return np.array([(o >> i & 1) * 2 + (e >> i & 1) for i in range(8)], dtype=np.float64)


def centred(x, signed):
    """a 16-bit code as a number about 0"""
    return np.where(x >= 32768, x - 65536, x) if signed else x - 32768


def to_samples(raw, m):
    v = pairs(raw, m["odd"])
    x = sum(v[i] * 4.0 ** m["pos"][i] for i in range(8)).astype(np.int64)
    return centred(x, m["signed"]).astype(float)


def score(x):
    """how far the strongest bin stands above the median, rows of x"""
    x = x - x.mean(axis=-1, keepdims=True)
    p = np.abs(np.fft.rfft(x * np.hanning(x.shape[-1]), axis=-1)) ** 2
    p = p[..., 3:]                      # not DC
    return p.max(axis=-1) / np.median(p, axis=-1)


def cmd_grab(args):
    raw = grab()
    path = args[0] if args else SNAP
    save(raw, path)
    print(f"{path}: 4096 words, {len(np.unique(raw))} different")
    for b in range(15, -1, -1):
        v = raw >> b & 1
        print(f"  raw bit {b:2d}: ones {v.mean():5.2f}, changes {np.mean(v[1:] != v[:-1]):5.2f}")


def cmd_order(args):
    raws = [load(p) for p in args] if args else [load(SNAP)]
    n = 1024                            # enough for the search; checked on all after
    perms = np.array(list(itertools.permutations(range(8))))       # line i -> pair perms[k][i]
    w = 4.0 ** perms                                                # (40320, 8)
    results = []
    for odd in ("hi", "lo"):
        v = pairs(raws[0][:n + 1], odd)[:, :n]
        for k0 in range(0, len(w), 5040):
            x = w[k0:k0 + 5040] @ v                                 # every order's samples
            for signed in (False, True):
                c = centred(x, signed)
                s = score(c)
                for k in np.argsort(s)[-20:]:
                    results.append((s[k], c[k].std(), odd, signed, perms[k0 + k].tolist()))
    # Bits above the signal are all copies of the sign: their order cannot
    # be told from the data, and moving one of them to the bottom changes
    # the score hardly at all (the whole signal just grows). Among the
    # orders that score within 2 % of the best, the smallest signal is the
    # one with those copies at the top, where they belong.
    best = max(r[0] for r in results)
    near = sorted((r for r in results if r[0] >= 0.98 * best), key=lambda r: r[1])
    print(f"{len(near)} orders score within 2 % of the best "
          "(score: strongest bin over the median; rms: the signal's size):")
    for s, rms, odd, signed, pos in near[:5]:
        print(f"  {s:12.0f}  rms {rms:9.1f}  odd half {odd}, "
              f"{'twos complement' if signed else 'offset binary'}, line i -> pair {pos}")
    s, rms, odd, signed, pos = near[0]
    m = {"odd": odd, "signed": bool(signed), "pos": pos}
    for i, raw in enumerate(raws):
        print(f"  burst {i}: score {score(to_samples(raw, m)[None, :])[0]:.0f} with it")
    # lines that carried the same in every burst: copies of the sign, whose
    # order among themselves these bursts cannot tell
    vs = [pairs(raw, odd) for raw in raws]
    same = [(i, j) for i in range(8) for j in range(i + 1, 8)
            if all(np.array_equal(v[i], v[j]) for v in vs)]
    if same:
        print("NOT KNOWN: lines that carried the same values throughout (pairs "
              + ", ".join(f"{pos[i]}/{pos[j]}" for i, j in same)
              + "): only copies of the sign here; a bigger signal tells them apart")
    os.makedirs(BUILD, exist_ok=True)
    json.dump(m, open(MAP, "w"))
    print(f"-> {MAP}: {m}")
    print("ADC bit of each line's pair: " + ", ".join(
        f"{name} D{2 * p + 1}_D{2 * p}" for name, p in zip(
            ["R3", "T3", "R5", "T5", "R6", "T6", "R7", "T7"], pos)))


def cmd_spectrum(args):
    raw = load(args[0]) if args else grab()
    if not os.path.exists(MAP):
        sys.exit(f"no {MAP}: run 'order' first")
    m = json.load(open(MAP))
    x = to_samples(raw, m)
    print(f"samples: min {x.min():.0f}, max {x.max():.0f}, mean {x.mean():.1f}, rms {x.std():.1f}")
    win = np.hanning(len(x))
    spec = np.abs(np.fft.rfft((x - x.mean()) * win)) / (win.sum() / 2) / 32768
    db = 20 * np.log10(spec + 1e-12)
    f = np.fft.rfftfreq(len(x), 1 / FS)
    shown = []
    print("strongest (MHz, dBFS):")
    for i in np.argsort(db)[::-1]:
        if i > 2 and all(abs(i - j) > 3 for j in shown):
            shown.append(i)
            print(f"  {f[i] / 1e6:8.3f}  {db[i]:6.1f}")
        if len(shown) == 10:
            break
    print(f"noise floor (median bin): {np.median(db):.1f} dBFS")
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    plt.figure(figsize=(12, 5))
    plt.plot(f / 1e6, db, lw=0.6)
    plt.xlabel("MHz")
    plt.ylabel(f"dBFS (Hann, {len(x)} points, {FS / len(x) / 1e3:.2f} kHz a bin)")
    plt.title("IC-705 ADC, raw, through our FPGA")
    plt.grid(alpha=0.3)
    plt.xlim(0, FS / 2e6)
    png = os.path.join(BUILD, "fpga_snap.png")
    plt.savefig(png, dpi=110, bbox_inches="tight")
    print(png)


def main():
    cmds = {"grab": cmd_grab, "order": cmd_order, "spectrum": cmd_spectrum}
    if len(sys.argv) < 2 or sys.argv[1] not in cmds:
        sys.exit(__doc__)
    cmds[sys.argv[1]](sys.argv[2:])


if __name__ == "__main__":
    main()
