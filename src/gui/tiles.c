/* What changed on the screen, in tiles (tiles.h). */
#include "FreeRTOS.h"
#include "task.h"
#include "tiles.h"

static uint32_t dirty[TILE_VIEWERS][TILE_WORDS];

void tiles_mark(int x1, int y1, int x2, int y2)
{
    int c1 = x1 / TILE_W, c2 = x2 / TILE_W, r1 = y1 / TILE_H, r2 = y2 / TILE_H;

    if (c2 >= TILE_COLS)
        c2 = TILE_COLS - 1;
    if (r2 >= TILE_ROWS)
        r2 = TILE_ROWS - 1;
    taskENTER_CRITICAL();
    for (int r = r1; r <= r2; r++)
        for (int c = c1; c <= c2; c++) {
            int t = r * TILE_COLS + c;

            for (int v = 0; v < TILE_VIEWERS; v++)
                dirty[v][t / 32] |= 1u << (t % 32);
        }
    taskEXIT_CRITICAL();
}

int tiles_take(int viewer, uint32_t bits[TILE_WORDS])
{
    int n = 0;

    taskENTER_CRITICAL();
    for (int i = 0; i < TILE_WORDS; i++) {
        bits[i] = dirty[viewer][i];
        dirty[viewer][i] = 0;
        n += __builtin_popcount(bits[i]);
    }
    taskEXIT_CRITICAL();
    return n;
}

void tiles_all(int viewer)
{
    taskENTER_CRITICAL();
    for (int t = 0; t < TILES; t++)
        dirty[viewer][t / 32] |= 1u << (t % 32);
    taskEXIT_CRITICAL();
}
