/* The band popup (band_popup.c), laid out as the stock BAND STACKING
 * REGISTER screen, opened by touching the MHz digits. Two pages, chosen by
 * the two tabs at the top, as tall as the keys but drawn as words with a
 * cyan line under the one shown, not as tiles; it opens on BAND:
 *
 *   BAND  LSB 7.100.000                   BAND    F-INP
 *                                         ====
 *   ----------------------------------------------------
 *   [ 1.8 ][ 3.5 ][  7  ][FM RADIO]
 *   [ 10  ][ 14  ][ 18  ][AIR BAND]
 *   [ 21  ][ 24  ][ 28  ][  GENE  ]
 *   [ 50  ][ 144 ][ 430 ][ return ]
 *
 * A touch on a band chooses it and closes the popup. Bands the radio
 * cannot receive yet are shown dim and do nothing.
 *
 * F-INP, a frequency typed in; the number takes the frequency's place in
 * the title row (until a key is touched, the frequency, dim):
 *
 *   BAND  [          14.195_ ]            BAND    F-INP
 *                                                 =====
 *   ----------------------------------------------------
 *   [ 1 ][ 2 ][ 3 ]  [ MHz ]  [      ]
 *   [ 4 ][ 5 ][ 6 ]  [ kHz ]  [ ENT  ]
 *   [ 7 ][ 8 ][ 9 ]           [      ]
 *   [ . ][ 0 ][DEL]  [ CLR ]  [return]
 *
 * MHz or kHz takes what was typed in that unit. ENT guesses: with a point,
 * MHz; without, MHz up to UI_FINP_MHZ_MAX, kHz above it ("145" is 145 MHz,
 * "7100" 7.100 MHz). A frequency the app takes closes the popup; one it
 * does not (out of range) turns the number red and leaves it there. */
#ifndef UI_BAND_POPUP_H
#define UI_BAND_POPUP_H

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#define UI_BAND_KEYS 15                 /* in the order drawn: by rows */
#define UI_FINP_MHZ_MAX 470             /* ENT, no point: MHz up to this, kHz above */

struct ui_band_item {
    const char *name;                   /* "1.8", "FM RADIO" (a space: two lines) */
    bool enabled;
};

struct ui_band_cbs {
    void (*chosen)(int key);            /* a band key touched */
    bool (*typed)(uint32_t hz);         /* F-INP: false if it cannot be tuned */
};

/* @items: UI_BAND_KEYS of them; @current: the band the radio is on, or -1;
 * @where: after the title, the mode and frequency */
void ui_band_popup_open(const struct ui_band_item *items, int current, const char *where,
                        const struct ui_band_cbs *cbs);

/* What F-INP makes of @text in @unit: 'M' MHz, 'K' kHz, 'E' ENT's guess;
 * 0 if it is not a frequency */
uint32_t ui_finp_hz(const char *text, int unit);

#endif
