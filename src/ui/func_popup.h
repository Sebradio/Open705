/* The FUNC popup (func_popup.c), opened by the FUNC soft key:
 *
 *   FUNCTION                               20M  14.100.000
 *   [ P.AMP  ][  NB    ][  NR    ][ NOTCH  ]
 *   [ P.AMP1 ][  ON    ][  OFF   ][ AUTO   ]
 *   [ COMP   ]
 *   [ ON 5   ]                                 [return]
 *
 * four tiles a row, the popup as tall as its rows (one or two)
 * at the bottom of the screen, over the scope, so the frequency stays in
 * sight.
 *
 * Each tile shows a function and its state, lit when it is on. A touch
 * steps it on (the caller works out the next state and shows it with
 * ui_func_popup_set); the popup stays open until the return key, a touch
 * outside it, or EXIT. Functions the mode or band does not have are dim. */
#ifndef UI_FUNC_POPUP_H
#define UI_FUNC_POPUP_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_FUNC_MAX 8                   /* two rows of four */

struct ui_func_item {
    const char *name;                   /* "P.AMP" */
    const char *value;                  /* "P.AMP1", "OFF" */
    bool on;                            /* lit */
    bool enabled;
};

/* @tapped: the tile touched, 0..n-1 */
void ui_func_popup_open(const struct ui_func_item *items, int n, const char *where,
                        void (*tapped)(int i));
/* optional long-press callback on a tile (set right after ui_func_popup_open) */
void ui_func_popup_on_hold(void (*held)(int i));
/* show tile @i as @item, if the popup is still open */
void ui_func_popup_set(int i, const struct ui_func_item *item);

#endif
