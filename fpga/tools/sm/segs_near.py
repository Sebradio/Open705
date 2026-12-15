#!/usr/bin/env python3
"""Print the drawn segments inside a box: segs_near.py page.svg x0 x1 y0 y1"""
import sys
sys.path.insert(0, __file__.rsplit('/', 1)[0] if '/' in __file__ else '.')
from segparse import load
x0, x1, y0, y1 = map(float, sys.argv[2:6])
for k, (p, q, sw, curve) in enumerate(load(sys.argv[1])):
    if (x0 <= p[0] <= x1 and y0 <= p[1] <= y1) or (x0 <= q[0] <= x1 and y0 <= q[1] <= y1):
        print("%5d  %7.2f,%7.2f -> %7.2f,%7.2f  %.3f%s" % (k, p[0], p[1], q[0], q[1], sw, ' curve' if curve else ''))
