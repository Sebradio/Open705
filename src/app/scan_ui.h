/* The SCAN control page (scan_ui.c). */
#ifndef SCAN_UI_H
#define SCAN_UI_H

#include "lvgl.h"

void scan_ui_build(lv_obj_t *root, int top, void (*exit)(void));
void scan_ui_closed(void);
void scan_ui_update(void);

#endif /* SCAN_UI_H */
