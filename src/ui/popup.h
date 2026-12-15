/* A popup over the current screen (popup.c): the screen dimmed, a card
 * with a cyan edge, a title, and a return key at its bottom right. The
 * return key, touching outside the card, or EXIT (radio_ui.c) closes it.
 * The mode and MULTI popups are built on this.
 *
 * They stack: ui_popup_push() opens one on top of the open one (the SPAN
 * popup's keypad), which stays in sight under it, as it is, until the new
 * one closes; ui_popup_open() closes them all first. Closing goes one at a
 * time. */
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
/* the same, on top of the open one (which stays, in sight, as it is) */
lv_obj_t *ui_popup_push(int x, int y, int w, int h, const char *title, ui_popup_closed_cb closed);
void ui_popup_close(void);              /* the top one */
void ui_popup_close_all(void);
/* the return key's icon drawn in the middle of @o (the soft keys' BACK too) */
void ui_return_icon(lv_obj_t *o);
/* the top popup's return key moved to x, y in its card and sized w x h,
 * in line with the popup's own keys */
void ui_popup_place_return(int x, int y, int w, int h);
bool ui_popup_is_open(void);

#endif
