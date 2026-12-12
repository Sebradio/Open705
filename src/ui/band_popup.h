/* The band popup (band_popup.c), laid out as the stock BAND STACKING
 * REGISTER screen, opened by touching the MHz digits:
 *
 *   BAND                                   LSB  7.100.000
 *   [ 1.8 ][ 3.5 ][  7  ][FM RADIO]
 *   [ 10  ][ 14  ][ 18  ][AIR BAND]
 *   [ 21  ][ 24  ][ 28  ][  GENE  ]
 *   [ 50  ][ 144 ][ 430 ]   [return]
 *
 * A touch on a band chooses it and closes the popup. Bands the radio
 * cannot receive yet are shown dim and do nothing. */
#ifndef UI_BAND_POPUP_H
#define UI_BAND_POPUP_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_BAND_KEYS 15                 /* in the order drawn: by rows */

struct ui_band_item {
    const char *name;                   /* "1.8", "FM RADIO" (a space: two lines) */
    bool enabled;
};

/* @items: UI_BAND_KEYS of them; @current: the band the radio is on, or -1;
 * @where: top right, the mode and frequency; @chosen: the key touched */
void ui_band_popup_open(const struct ui_band_item *items, int current, const char *where,
                        void (*chosen)(int key));

#endif
