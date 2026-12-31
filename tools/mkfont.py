#!/usr/bin/env python3
"""Make an LVGL 9 bitmap font (lv_font_fmt_txt, 4 bits a pixel) from a TTF.

lv_font_conv does the same job, but it needs a newer Node than the build
machine has; this one needs only Pillow and fontTools (pip install pillow
fonttools). No kerning, no compression.

    python tools/mkfont.py TTF SIZE NAME OUT.c [--chars CHARS] [--tabular] [--variation NAME]

  --chars    the characters to include (default: printable ASCII, ± · °
             and the arrows ← → ▲ ▼ ◀ ▶)
  --tabular  every digit gets the widest digit's advance, centred in it, so a
             number keeps its width while it changes (the frequency display)
  --variation  a named instance of a variable font ("SemiBold" of Saira-VF)
  --tight    the line height and baseline from the glyphs given, not the
             font's ascent and descent: Saira's ascent is far above its
             digits, which then sat low in their line (the frequency)
  --fallback TTF[:VARIATION]  a font for the characters the first one does
             not have (Atkinson Hyperlegible has no arrows: Saira's)

The triangles ▲ ▼ ◀ ▶, when neither font has them, are drawn here: filled,
as high as a capital H, on the baseline.

The bitmap of each glyph is its box, row by row, two pixels a byte (high
nibble first), with no padding between rows: what lv_font_get_bitmap_fmt_txt()
reads for bpp 4, LV_FONT_FMT_TXT_PLAIN.
"""
import argparse
from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont

ASCII = ''.join(chr(c) for c in range(32, 127)) + '°±·←→▲▼◀▶■àâäçéèêëîïôöùûüÿÀÂÄÇÉÈÊËÎÏÔÖÙÛÜŸ'
TRIANGLES = '▲▼◀▶■'


def triangle(font, ch):
    """A filled triangle as high as a capital H, on the baseline: as glyph()"""
    h = font.getbbox('H', anchor='ls')
    cap = h[3] - h[1]
    w = cap if ch in '▲▼■' else cap * 3 // 4 + 1  # pointing sideways: a little narrower
    s = 4                                         # drawn 4x, then scaled down: smooth edges
    im = Image.new('L', (w * s, cap * s), 0)
    pts = {'▲': [(0, cap), (w / 2, 0), (w, cap)], '▼': [(0, 0), (w, 0), (w / 2, cap)],
           '◀': [(w, 0), (w, cap), (0, cap / 2)], '▶': [(0, 0), (w, cap / 2), (0, cap)], '■': [(0, 1), (w, 1), (w, cap - 1), (0, cap - 1)]}[ch]
    ImageDraw.Draw(im).polygon([(x * s, y * s) for x, y in pts], fill=255)
    im = im.resize((w, cap), Image.LANCZOS)
    px = [(v * 15 + 127) // 255 for v in im.tobytes()]
    adv = w + max(2, cap // 3)
    return round(adv * 16), w, cap, max(1, cap // 6), 0, px


def glyph(font, ch, ascent, tab_adv=None):
    """(adv_w in 1/16 px, box_w, box_h, ofs_x, ofs_y, 4-bit pixels)"""
    adv = font.getlength(ch)
    if ch == ' ':                       # Montserrat's space is thin at small sizes
        adv = max(adv, font.size * 0.3)
    x0, y0, x1, y1 = font.getbbox(ch, anchor='ls')     # relative to the baseline
    shift = 0
    if tab_adv is not None:
        shift = round((tab_adv - adv) / 2)
        adv = tab_adv
    if x1 <= x0 or y1 <= y0:
        return round(adv * 16), 0, 0, 0, 0, []
    w, h = x1 - x0, y1 - y0
    im = Image.new('L', (w, h), 0)
    ImageDraw.Draw(im).text((-x0, -y0), ch, font=font, fill=255, anchor='ls')
    px = [(v * 15 + 127) // 255 for v in im.tobytes()]
    # trim empty rows and columns that Pillow's box can include
    rows = [px[r * w:(r + 1) * w] for r in range(h)]
    while rows and not any(rows[0]):
        rows.pop(0); y0 += 1
    while rows and not any(rows[-1]):
        rows.pop(); y1 -= 1
    if not rows:
        return round(adv * 16), 0, 0, 0, 0, []
    left = min(next(i for i, v in enumerate(r) if v) for r in rows if any(r))
    right = max(len(r) - next(i for i, v in enumerate(reversed(r)) if v) for r in rows if any(r))
    rows = [r[left:right] for r in rows]
    x0 += left
    w, h = right - left, len(rows)
    return (round(adv * 16), w, h, x0 + shift, -y1, [v for r in rows for v in r])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ttf'); ap.add_argument('size', type=int)
    ap.add_argument('name'); ap.add_argument('out')
    ap.add_argument('--chars', default=ASCII)
    ap.add_argument('--tabular', action='store_true')
    ap.add_argument('--variation')
    ap.add_argument('--tight', action='store_true')
    ap.add_argument('--fallback')
    a = ap.parse_args()

    font = ImageFont.truetype(a.ttf, a.size)
    if a.variation:
        font.set_variation_by_name(a.variation)
    has = TTFont(a.ttf).getBestCmap()
    fb, fb_has = None, {}
    if a.fallback:
        path, _, var = a.fallback.partition(':')
        fb = ImageFont.truetype(path, a.size)
        if var:
            fb.set_variation_by_name(var)
        fb_has = TTFont(path).getBestCmap()
    ascent, descent = font.getmetrics()
    chars = sorted(set(a.chars))
    tab = max(font.getlength(d) for d in '0123456789') if a.tabular else None

    bitmap, dscs, kept = [], [], []
    for ch in chars:
        if ord(ch) in has:
            g = glyph(font, ch, ascent, tab if ch.isdigit() else None)
        elif fb and ord(ch) in fb_has:
            g = glyph(fb, ch, ascent)
        elif ch in TRIANGLES:
            g = triangle(font, ch)
        else:
            continue                    # not in the font: left out (LVGL shows nothing)
        adv, w, h, ox, oy, px = g
        kept.append(ch)
        dscs.append((len(bitmap), adv, w, h, ox, oy, ch))
        if len(px) % 2:
            px.append(0)
        bitmap += [(px[i] << 4) | px[i + 1] for i in range(0, len(px), 2)]

    chars = kept
    # contiguous runs of code points become FORMAT0_TINY ranges
    runs, start = [], 0
    for i in range(1, len(chars) + 1):
        if i == len(chars) or ord(chars[i]) != ord(chars[i - 1]) + 1:
            runs.append((ord(chars[start]), i - start, start + 1)); start = i

    o = []
    o.append('/* %s: %s at %d px, 4 bpp, made by tools/mkfont.py%s. */'
             % (a.name, a.ttf.replace('\\', '/').split('/')[-1], a.size,
                ', tabular digits' if a.tabular else ''))
    o.append('#include "lvgl.h"\n')
    o.append('static const uint8_t glyph_bitmap[] = {')
    for i in range(0, len(bitmap), 16):
        o.append('    ' + ', '.join('0x%02x' % b for b in bitmap[i:i + 16]) + ',')
    if not bitmap:
        o.append('    0')
    o.append('};\n')
    o.append('static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {')
    o.append('    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},')
    for idx, adv, w, h, ox, oy, ch in dscs:
        o.append('    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, .ofs_x = %d, .ofs_y = %d}, /* U+%04X */'
                 % (idx, adv, w, h, ox, oy, ord(ch)))
    o.append('};\n')
    o.append('static const lv_font_fmt_txt_cmap_t cmaps[] = {')
    for first, n, gid in runs:
        o.append('    {.range_start = %d, .range_length = %d, .glyph_id_start = %d, .unicode_list = NULL,'
                 ' .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},'
                 % (first, n, gid))
    o.append('};\n')
    o.append('static const lv_font_fmt_txt_dsc_t font_dsc = {')
    o.append('    .glyph_bitmap = glyph_bitmap, .glyph_dsc = glyph_dsc, .cmaps = cmaps,')
    o.append('    .kern_dsc = NULL, .kern_scale = 0, .cmap_num = %d, .bpp = 4, .kern_classes = 0,' % len(runs))
    o.append('    .bitmap_format = LV_FONT_FMT_TXT_PLAIN,')
    o.append('};\n')
    o.append('const lv_font_t %s = {' % a.name)
    o.append('    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,')
    o.append('    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,')
    if a.tight:                         # the glyphs' own top and bottom
        boxes = [(oy + h, -oy) for _, _, w, h, _, oy, _ in dscs if w and h]
        ascent = max(t for t, _ in boxes)
        descent = max(0, max(d for _, d in boxes))
    o.append('    .line_height = %d, .base_line = %d,' % (ascent + descent, descent))
    o.append('    .subpx = LV_FONT_SUBPX_NONE, .underline_position = -1, .underline_thickness = 1,')
    o.append('    .dsc = &font_dsc,')
    o.append('};')
    open(a.out, 'w', newline='\n').write('\n'.join(o) + '\n')


if __name__ == '__main__':
    main()
