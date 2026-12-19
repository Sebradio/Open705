/* MENU 2 -> DV GW page (dvgw_ui.c): Wi-Fi Digital Voice Network Monitor. */
#ifndef DVGW_UI_H
#define DVGW_UI_H

#include "lvgl.h"

void dvgw_ui_build(lv_obj_t *root, int top, void (*exit)(void), void (*open_wifi)(void));
void dvgw_ui_update(void);
void dvgw_ui_closed(void);
void dvgw_ui_dial(int steps);
void dvgw_ui_push(void);

#endif
