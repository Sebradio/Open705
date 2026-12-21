/* Full-screen MeshCore Companion Wi-Fi Monitor, Map & TX Keyboard UI (meshcore_ui.c). */
#ifndef APP_MESHCORE_UI_H
#define APP_MESHCORE_UI_H

#include "lvgl.h"

void meshcore_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void));
void meshcore_ui_update(void);
void meshcore_ui_dial(int steps);
int  meshcore_ui_back(void);            /* 1 if keyboard was closed, 0 to exit page */
void meshcore_ui_closed(void);

#endif
