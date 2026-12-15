#!/usr/bin/env python3
"""Trace IC521's pins on a service-manual page.

    trace.py page.svg page.html     (pdftocairo -svg, pdftotext -bbox)

Wires are the thin straight stroked segments. Two join when an end of one
lies on the other (ends meeting, or a T); plain crossings do not join.
Left out of the joining: Bezier pieces (dots, arcs), buses (thick lines),
and the outlines of the IC521 symbols (every pin would join through them).

For each ball: its pin name, the net its pin line belongs to, and the words
on that net: labels sitting on its wires or at its loose ends, parts and
values. Output: ball, pin name, segments, pin end x,y, words [other balls].
"""
import re, sys, math, collections
sys.path.insert(0, __file__.rsplit('/', 1)[0] if '/' in __file__ else '.')
from segparse import load

svgf, htmlf = sys.argv[1], sys.argv[2]
EPS = 0.6
G = 8.0

html = open(htmlf).read()
words = [(float(a), float(b), float(c), float(d), t) for a, b, c, d, t in
         re.findall(r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="([\d.]+)">([^<]*)</word>', html)]

raw = load(svgf)
segs = [(p, q) for p, q, sw, curve in raw]
skip = {k for k, (p, q, sw, curve) in enumerate(raw) if curve or sw >= 0.9}

grid = collections.defaultdict(list)
for k, (p, q) in enumerate(segs):
    x0, x1 = sorted((p[0], q[0])); y0, y1 = sorted((p[1], q[1]))
    for gx in range(int((x0 - 1) // G), int((x1 + 1) // G) + 1):
        for gy in range(int((y0 - 1) // G), int((y1 + 1) // G) + 1):
            grid[gx, gy].append(k)
def near(p):
    return grid.get((int(p[0] // G), int(p[1] // G)), [])

def on_seg(p, s, eps=EPS):
    (x1, y1), (x2, y2) = s
    L = math.dist(s[0], s[1])
    t = ((p[0] - x1) * (x2 - x1) + (p[1] - y1) * (y2 - y1)) / (L * L)
    if t < -eps / L or t > 1 + eps / L:
        return False
    return math.dist(p, (x1 + t * (x2 - x1), y1 + t * (y2 - y1))) < eps

# ---------------------------------------------------------------- balls
BALL = re.compile(r'^[A-HJ-NPRT](1[0-6]|[1-9])$')
def is_pin_text(w):
    return abs((w[3] - w[1]) - 6.7) < 0.3

balls, symtext = [], set()
for w in words:
    if not (BALL.match(w[4]) and is_pin_text(w)):
        continue
    cand = [v for v in words if v is not w and is_pin_text(v) and abs(v[1] - w[1] - 2.2) < 0.8
            and (0 < v[0] - w[2] < 12 or 0 < w[0] - v[2] < 12)]
    v = min(cand, key=lambda v: min(abs(v[0] - w[2]), abs(w[0] - v[2]))) if cand else None
    balls.append((w, v[4] if v else '?', v))
    symtext.add(w)
    if v:
        symtext.add(v)

pins = {}
for w, name, v in balls:
    yc = w[1] + 5.0
    best = None
    for k in set(near(((w[0] + w[2]) / 2, yc)) + near(((w[0] + w[2]) / 2, yc + 3))):
        if k in skip:
            continue
        p, q = segs[k]
        if abs(p[1] - q[1]) < 0.05 and abs(p[1] - yc) < 2.5:
            x0, x1 = sorted((p[0], q[0]))
            if x0 - 1 <= (w[0] + w[2]) / 2 <= x1 + 1 and x1 - x0 < 40:
                if best is None or abs(p[1] - yc) < abs(segs[best][0][1] - yc):
                    best = k
    pins[w[4]] = best

# the symbol outlines
box = set()
for (w, name, v) in balls:
    k = pins[w[4]]
    if k is None or v is None:
        continue
    p, q = segs[k]
    inner = p if abs(p[0] - v[0]) < abs(q[0] - v[0]) else q
    for j in near(inner):
        if j != k and j not in skip and on_seg(inner, segs[j]) and abs(segs[j][0][0] - segs[j][1][0]) < 0.05:
            box.add(j)
changed = True
while changed:
    changed = False
    for j in list(box):
        for end in segs[j]:
            for i in near(end):
                if i not in box and i not in skip and math.dist(segs[i][0], segs[i][1]) > 30 and \
                        (math.dist(segs[i][0], end) < EPS or math.dist(segs[i][1], end) < EPS):
                    box.add(i); changed = True
skip |= box

# ---------------------------------------------------------------- nets
parent = list(range(len(segs)))
def find(i):
    while parent[i] != i:
        parent[i] = parent[parent[i]]; i = parent[i]
    return i
for k, (p, q) in enumerate(segs):
    if k in skip:
        continue
    for end in (p, q):
        for j in near(end):
            if j != k and j not in skip and on_seg(end, segs[j]):
                parent[find(k)] = find(j)
comp = collections.defaultdict(list)
for k in range(len(segs)):
    if k not in skip:
        comp[find(k)].append(k)

def dist_box(p, w):
    cx = min(max(p[0], w[0]), w[2]); cy = min(max(p[1], w[1]), w[3])
    return math.dist(p, (cx, cy))

def net_words(c, root):
    found = {}
    for j in c:
        p, q = segs[j]
        # a label sitting on a horizontal wire: its box's bottom just at the wire
        if abs(p[1] - q[1]) < 0.05:
            x0, x1 = sorted((p[0], q[0]))
            for w in words:
                if w in symtext:
                    continue
                if w[3] - 2.5 <= p[1] <= w[3] + 1.0 and w[0] < x1 and w[2] > x0:
                    found[w[4]] = 0.0
        # words at a loose end (bus entries, part pins)
        for end in (p, q):
            if any(i != j and i not in skip and find(i) == root and on_seg(end, segs[i]) for i in near(end)):
                continue
            for w in words:
                if w in symtext:
                    continue
                d = dist_box(end, w)
                if d < 3:
                    found[w[4]] = min(found.get(w[4], 9), d)
    return [t for t, d in sorted(found.items(), key=lambda kv: kv[1])]

pin_segs = {k: b for b, k in pins.items() if k is not None}
rows = []
for w, name, v in balls:
    k = pins[w[4]]
    if k is None:
        rows.append((w[4], name, '-', '', 'NO-PIN-LINE')); continue
    root = find(k)
    c = comp[root]
    others = sorted(pin_segs[j] for j in c if j in pin_segs and j != k)
    if len(c) > 400:
        rows.append((w[4], name, len(c), '', 'BIG ' + ' '.join(others[:6]))); continue
    p, q = segs[k]
    outer = p if v is None or abs(p[0] - v[0]) > abs(q[0] - v[0]) else q
    # a bare stub, or a stub with an X (two diagonals) at its end: no wire
    diag = [j for j in c if j != k and abs(segs[j][0][0] - segs[j][1][0]) > 0.5
            and abs(segs[j][0][1] - segs[j][1][1]) > 0.5 and math.dist(segs[j][0], segs[j][1]) < 5]
    if len(c) == 1:
        rows.append((w[4], name, 1, '%.0f,%.0f' % outer, 'STUB (no wire, no X)')); continue
    if len(c) == 3 and len(diag) == 2:
        rows.append((w[4], name, 3, '%.0f,%.0f' % outer, 'NC (X)')); continue
    txt = ' '.join(net_words(c, root)[:10])
    if others:
        txt += '  [' + ' '.join(others) + ']'
    rows.append((w[4], name, len(c), '%.0f,%.0f' % outer, txt))

for r in sorted(rows, key=lambda r: (r[0][0], int(r[0][1:]))):
    print("%-4s %-24s %4s %-9s %s" % r)
print(len(rows), "balls,", len(box), "outline segments")
