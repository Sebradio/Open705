import re, math
def load(svgf):
    """Every straight stroked segment of a pdftocairo SVG page, as
    (p, q, width, curve): curve is True for the chord of a Bezier piece
    (junction dots and arcs), which is not a wire."""
    svg = open(svgf).read()
    body = svg[svg.index('</defs>'):]
    out = []
    for attrs in re.findall(r'<path ([^>]*)/>', body):
        st = re.search(r'style="([^"]*)"', attrs).group(1)
        if 'stroke:none' in st:
            continue
        sw = float(re.search(r'stroke-width:([\d.]+)', st).group(1))
        m = re.search(r'transform="matrix\(([^)]*)\)"', attrs)
        a, b, c, d, e, f = [float(v) for v in m.group(1).split(',')] if m else (1, 0, 0, 1, 0, 0)
        tf = lambda p: (a * p[0] + c * p[1] + e, b * p[0] + d * p[1] + f)
        dd = re.search(r' d="([^"]*)"', attrs).group(1)
        toks = re.findall(r'[MLCZ]|-?[\d.]+(?:e-?\d+)?', dd)
        i, cur, start = 0, None, None
        while i < len(toks):
            t = toks[i]
            if t == 'M':
                cur = start = (float(toks[i + 1]), float(toks[i + 2])); i += 3
            elif t == 'L':
                nxt = (float(toks[i + 1]), float(toks[i + 2])); i += 3
                p, q = tf(cur), tf(nxt)
                if math.dist(p, q) > 0.05:
                    out.append((p, q, sw, False))
                cur = nxt
            elif t == 'C':
                nxt = (float(toks[i + 5]), float(toks[i + 6])); i += 7
                p, q = tf(cur), tf(nxt)
                if math.dist(p, q) > 0.05:
                    out.append((p, q, sw, True))
                cur = nxt
            elif t == 'Z':
                if cur and start and math.dist(tf(cur), tf(start)) > 0.05:
                    out.append((tf(cur), tf(start), sw, False))
                cur = start; i += 1
            else:
                i += 1
    return out
