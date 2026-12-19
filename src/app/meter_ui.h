/* The METER multi-bargraph page (meter_ui.c). */
#ifndef METER_UI_H
#define METER_UI_H

#include "lvgl.h"

void meter_ui_build(lv_obj_t *root, int top, void (*exit)(void));
void meter_ui_closed(void);
void meter_ui_update(void);

#endif /* METER_UI_H */
