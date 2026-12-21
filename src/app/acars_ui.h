/* Full-screen ACARS / VDL2 Aviation Monitor & OSM Map Viewer (acars_ui.c). */
#ifndef APP_ACARS_UI_H
#define APP_ACARS_UI_H

#include "lvgl.h"

void acars_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void));
void acars_ui_update(void);
void acars_ui_dial(int steps);
void acars_ui_closed(void);

#endif
