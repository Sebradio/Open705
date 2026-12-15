#!/usr/bin/env python3
"""Dump the words of a pdftotext -bbox page as lines: x y size text,
grouped into text rows (same y within 1.5 pt), sorted top to bottom."""
import re, sys
html = open(sys.argv[1]).read()
words = [(float(a), float(b), float(c), float(d), t) for a, b, c, d, t in
         re.findall(r'<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="([\d.]+)">([^<]*)</word>', html)]
x0, x1 = (float(sys.argv[2]), float(sys.argv[3])) if len(sys.argv) > 3 else (0, 9999)
y0, y1 = (float(sys.argv[4]), float(sys.argv[5])) if len(sys.argv) > 5 else (0, 9999)
for w in sorted(words, key=lambda w: (round(w[1]), w[0])):
    if x0 <= w[0] <= x1 and y0 <= w[1] <= y1:
        print("%7.1f %7.1f %4.1f %s" % (w[0], w[1], w[3] - w[1], w[4]))
