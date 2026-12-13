/* What changed on the screen (tiles.c), for the web page: the LCD in tiles
 * of TILE_W x TILE_H pixels, and for each viewer the tiles drawn since it
 * last took them. The flush marks them (lv_port.c, the gui task); the
 * Wi-Fi task takes them (web.c). */
#ifndef TILES_H
#define TILES_H

#include <stdint.h>
#include "board.h"

#define TILE_W       32
#define TILE_H       16
#define TILE_COLS    (LCD_W / TILE_W)
#define TILE_ROWS    (LCD_H / TILE_H)
#define TILES        (TILE_COLS * TILE_ROWS)
#define TILE_WORDS   ((TILES + 31) / 32)
#define TILE_VIEWERS 2

/* pixels x1..x2, y1..y2 (inclusive) were drawn */
void tiles_mark(int x1, int y1, int x2, int y2);
/* the tiles @viewer has not seen, into @bits (bit i: tile i, row by row),
 * and forgotten; returns how many */
int tiles_take(int viewer, uint32_t bits[TILE_WORDS]);
void tiles_all(int viewer);             /* a new viewer: the whole screen */

#endif
