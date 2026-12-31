#ifndef APP_FT8_PANEL_H
#define APP_FT8_PANEL_H

#include "lvgl.h"

/* Create the Option 1 FT8/FT4 overlay panel on the main VFO screen (y = 86..272) */
void ft8_panel_create(lv_obj_t *screen);

/* Periodic UI sync called from radio_ui_update() */
void ft8_panel_sync(void);

/* Open FT8 (is_ft4=0) or FT4 (is_ft4=1) on RADIO_USB */
void ft8_panel_open(int is_ft4);

/* Close FT8/FT4 panel and return to normal USB scope view */
void ft8_panel_close(void);

/* Handle physical EXIT key (returns 1 if consumed: subpage -> list -> close) */
int  ft8_panel_key_exit(void);

/* Scroll list / logs with dial when browsing (returns 1 if consumed, 0 to let VFO tune) */
int  ft8_panel_dial(int steps);

#endif
