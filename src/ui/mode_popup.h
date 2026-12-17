/* The mode popup and the filter popup (mode_popup.c), apart, as stock has
 * them:
 *
 *   MODE [1][2]                            20M  14.100.000
 *   [ LSB ][ USB ][ CW  ][ CW-R ]
 *   [ RTTY][ AM  ][ FM  ][ WFM  ]
 *
 *   MODE [1][2]                             2M  145.500.000
 *   [  DV  ][ DMR  ][ YSF  ][ P25  ]
 *   [D-STAR][      ][ C4FM ][      ]
 *   [ M17  ][NXDN-N][ NXDN ][      ]
 *   [      ][ 4800 ][ 9600 ][      ]
 *
 *   FILTER (USB)                           20M  14.100.000
 *   [  3.0k  ][  2.4k  ][  1.8k  ]               each with its passband
 *   [5.0k][4.0k][3.0k][2.4k][1.8k]               SSB: two wider, narrow tiles
 *
 * Eight modes a page; with more, the tabs [1][2] beside the title turn the
 * page (the current one cyan), as stock's MODE screen does, and the popup
 * opens on the page of the current mode. A touch on a tile chooses it and
 * marks it; the popup stays open to try another, until the return key, a
 * touch outside or EXIT. Tiles the radio cannot do yet are shown dim and
 * do nothing. */
#ifndef UI_MODE_POPUP_H
#define UI_MODE_POPUP_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_MODE_PAGE  8                 /* modes a page */
#define UI_MODE_MAX   16
#define UI_FILTER_MAX 5

struct ui_mode_item {
    const char *name;                   /* "USB" */
    const char *sub;                    /* small text under it, or 0 */
    bool enabled;
};

struct ui_filter_item {
    int bw_hz;                          /* drawn and shown as "2.4k"; 0 = none */
    bool enabled;
};

/* @n modes (kept by the caller while the popup is open), @current marked
 * (-1 none); @where (may be 0) top right; @chosen gets the mode touched */
void ui_mode_popup_open(const struct ui_mode_item *modes, int n, int current,
                        const char *where, void (*chosen)(int mode));

/* @title ("FILTER (USB)"); @n filters, @current marked (-1 none); @where
 * (may be 0) top right; @chosen gets the filter touched */
void ui_filter_popup_open(const char *title, const struct ui_filter_item *filters, int n,
                          int current, const char *where, void (*chosen)(int filter));

#endif
