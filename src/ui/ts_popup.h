/* The TS popup (ts_popup.c), opened by holding the kHz digits, as the
 * stock TS screen:
 *
 *   TS (USB)                               40M  7.100.000
 *   [0.1k][0.5k][ 1k ][ 5k ][6.25k][8.33k][ 9k ]
 *   [10k ][12.5k][20k][25k ][ 50k ][100k ] [return]
 *
 * at the bottom of the screen, over the scope, so the frequency stays in
 * sight.
 *
 * A touch on a step chooses it and marks it; the popup stays open until
 * the return key, a touch outside or EXIT. */
#ifndef UI_TS_POPUP_H
#define UI_TS_POPUP_H

#include "lvgl.h"

#define UI_TS_MAX 13                    /* 7 in the top row, 6 beside the return key */

/* @names: @n steps ("0.1k"); @current marked; @chosen: the step touched */
void ui_ts_popup_open(const char *title, const char *const *names, int n, int current,
                      const char *where, void (*chosen)(int i));

#endif
