/* The row of soft keys along the bottom of the main screen (softkeys.c).
 * Each key shows a name and, under it, the current value ("MODE" / "USB");
 * an active key (a function that is on) has a cyan border, cyan value and
 * a short cyan bar at its foot. Functions with a key of their own on the
 * radio (MENU, FUNCTION...) do not get a soft key. */
#ifndef UI_SOFTKEYS_H
#define UI_SOFTKEYS_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_SOFTKEYS_Y 234
#define UI_SOFTKEYS_HEIGHT 38
#define UI_SOFTKEYS_MAX 8

typedef void (*ui_softkey_cb)(int index);

lv_obj_t *ui_softkeys_create(lv_obj_t *parent, int count, ui_softkey_cb cb);
/* Key @i: @value 0 or "" shows the name alone, centred */
void ui_softkeys_set(lv_obj_t *keys, int i, const char *name, const char *value, bool active);
void ui_softkeys_enable(lv_obj_t *keys, int i, bool enabled);
/* key @i held calls @cb (one hold callback for the row); its release
 * then is not a click */
void ui_softkeys_hold(lv_obj_t *keys, int i, ui_softkey_cb cb);
/* key @i a return key: the popups' return icon, no text */
void ui_softkeys_return(lv_obj_t *keys, int i);
/* key @i's value (or lone name) in @font: arrows, larger */
void ui_softkeys_font(lv_obj_t *keys, int i, const lv_font_t *font);

#endif
