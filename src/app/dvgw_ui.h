/* Dedicated MMDVM / DV Gateway Mode screen (dvgw_ui.c):
 * Replaces the RF frequency / S-meter / spectrum with a full QSO-One / Pi-Star
 * style dashboard (TG / Reflector display, live QSO + AF VU meter, Last Heard,
 * direct TG numeric keypad, network selector, and 1-tap return to RF mode). */
#ifndef DVGW_UI_H
#define DVGW_UI_H

#include "lvgl.h"

void dvgw_ui_build(lv_obj_t *root, void (*exit_rf)(void), void (*open_wifi)(void));
void dvgw_ui_update(void);
void dvgw_ui_closed(void);
void dvgw_ui_dial(int steps);
void dvgw_ui_push(void);
int  dvgw_ui_back(void);                /* 1 if it closed keypad/network overlay */

#endif
