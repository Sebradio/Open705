/* The bar meter (meter.c), in the stock IC-705's look: two scales, each
 * a row of figures over a thin bar.
 *
 *   S  1   3   5   7   9   +20     +60dB      receiving: the signal
 *      ==========-------------------------
 *   Po 0        2.5       5         10W       the lower scale: one of
 *      ====-------------------------------    Po SWR ALC COMP VD ID
 *
 * While transmitting the upper scale is Po. A touch on the meter moves
 * the lower scale to the next quantity, as on the stock radio.
 *
 * A quantity not known (no calibration, not measured) is -1: its bar stays
 * dark. */
#ifndef UI_METER_H
#define UI_METER_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_METER_WIDTH  160
#define UI_METER_HEIGHT 40

#define UI_METER_S_NONE (-1000)         /* no signal reading */

enum ui_meter_lower { UI_METER_PO, UI_METER_SWR, UI_METER_ALC, UI_METER_COMP, UI_METER_VD,
                      UI_METER_ID, UI_METER_LOWER_COUNT };

struct ui_meter {
    bool tx;                            /* transmitting: the upper scale is Po */
    int s_db;                           /* the signal, dB relative to S9; UI_METER_S_NONE */
    int po_mw;                          /* output power, mW */
    int swr_g;                          /* the reflection, |G| x 1023 (SWR 2 = 341) */
    int swr_x10;                        /* SWR x 10 (15 = 1.5), for figures */
    int alc;                            /* ALC, 0..100 % of its scale */
    int comp_db;                        /* speech compression, dB */
    int vd_mv;                          /* the supply, mV */
    int id_ma;                          /* the drain current, mA */
};

lv_obj_t *ui_meter_create(lv_obj_t *parent, int x, int y);
/* Show @m; redraws only when a bar or the scales change */
void ui_meter_set(lv_obj_t *meter, const struct ui_meter *m);
/* The lower scale's quantity (a touch moves it on) */
enum ui_meter_lower ui_meter_lower(lv_obj_t *meter);
/* the enlarged scope's small meter, as stock's: "S/SWR" (S and the lower
 * scale's tag) before a bar between two rules, the S scale over it, the
 * lower scale's while transmitting; a touch moves the lower scale on, as
 * on the large meter. 22 rows high */
void ui_meter_set_compact(lv_obj_t *meter);

#endif
