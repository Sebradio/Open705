/* Rectangles and text in the frame buffer, nothing more. */
#include "board.h"
#include "draw.h"
#include "font.h"

void draw_fill(int x, int y, int w, int h, uint16_t colour)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            FB[j * LCD_W + i] = colour;
}

void draw_text(const char *s, int x, int y, int scale, uint16_t fg, uint16_t bg)
{
    for (; *s; s++, x += 8 * scale) {
        const unsigned char *g = font8x16[(*s >= 32 && *s < 127 ? *s : '?') - 32];

        for (int row = 0; row < 16; row++)
            for (int col = 0; col < 8; col++)
                draw_fill(x + col * scale, y + row * scale, scale, scale,
                          g[row] >> (7 - col) & 1 ? fg : bg);
    }
}
