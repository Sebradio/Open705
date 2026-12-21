/* Full-screen APRS OpenStreetMap Map & Station Viewer (aprs_ui.c). */
#ifndef APP_APRS_UI_H
#define APP_APRS_UI_H

#include "lvgl.h"

void aprs_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void));
void aprs_ui_update(void);
void aprs_ui_dial(int steps);
void aprs_ui_closed(void);

#endif
