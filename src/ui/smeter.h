/* The analog S-meter (smeter.c): an arc from S1 to +60 dB, lit up to the
 * reading (cyan to green to S9, amber at S9, red over), a needle, and the
 * reading in figures ("S7", "S9+10") at its foot. */
#ifndef UI_SMETER_H
#define UI_SMETER_H

#include "lvgl.h"

#define UI_SMETER_WIDTH 124
#define UI_SMETER_HEIGHT 74

#define UI_SMETER_NONE (-1000)          /* no reading: arc dark, "S--" */

lv_obj_t *ui_smeter_create(lv_obj_t *parent, int x, int y);
/* The reading in dB relative to S9 (S1 = -48, 6 dB an S unit), or
 * UI_SMETER_NONE. Redraws only when it moves. */
void ui_smeter_set(lv_obj_t *meter, int db);

#endif
