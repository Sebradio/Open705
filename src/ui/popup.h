/* A popup over the current screen (popup.c): the screen dimmed, a card
 * with a cyan edge, a title, and a return key at its bottom right. One
 * at a time; the return key, touching outside the card, or EXIT
 * (radio_ui.c) closes it. The mode and MULTI popups are built on this. */
#ifndef UI_POPUP_H
#define UI_POPUP_H

#include <stdbool.h>
#include "lvgl.h"

/* the return key, at the card's bottom right (10 from the right edge, 8
 * from the bottom): what goes in the card keeps clear of it */
#define UI_POPUP_RETURN_W 88
#define UI_POPUP_RETURN_H 36

typedef void (*ui_popup_closed_cb)(void);

/* The card, at x, y, w, h on the screen, with @title at its top left.
 * Closes any popup already open. @closed (may be 0) is called once when it
 * goes, however it goes. */
lv_obj_t *ui_popup_open(int x, int y, int w, int h, const char *title, ui_popup_closed_cb closed);
void ui_popup_close(void);
/* the return key's icon drawn in the middle of @o (the soft keys' BACK too) */
void ui_return_icon(lv_obj_t *o);
bool ui_popup_is_open(void);

#endif
