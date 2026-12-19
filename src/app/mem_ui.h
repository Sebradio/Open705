/* The MEMORY and DV MEMORY pages (mem_ui.c). */
#ifndef MEM_UI_H
#define MEM_UI_H

#include "lvgl.h"

void mem_ui_build(lv_obj_t *root, int top, int dv_only, void (*exit)(void), void (*close_all)(void));
void mem_ui_closed(void);
void mem_ui_update(void);
void mem_ui_dial(int steps);
void mem_ui_push(void);

#endif /* MEM_UI_H */
