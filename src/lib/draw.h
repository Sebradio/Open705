/* draw.c: rectangles and 8x16 text in the frame buffer (board.h: FB). */
#ifndef DRAW_H
#define DRAW_H

#include <stdint.h>

#define RGB(r, g, b) (uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3)

void draw_fill(int x, int y, int w, int h, uint16_t colour);
/* @s at (@x, @y), each pixel of the font @scale x @scale */
void draw_text(const char *s, int x, int y, int scale, uint16_t fg, uint16_t bg);

#endif
