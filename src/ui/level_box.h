/* The box beside the AF/RF-SQL knob (level_box.c), as the stock firmware
 * shows it: in the bottom left corner, one cell per setting the knob
 * reaches, stacked upwards from the bottom of the screen:
 *
 *   +------------------+
 *   |  RF GAIN         |   not selected: black, white text, a cyan bar
 *   |    [##########]  |
 *   |       100%       |
 *   +------------------+
 *   |  SQL             |   selected (what the knob moves): light blue,
 *   |    [###.......]  |   black text, an orange bar
 *   |       18%        |
 *   +------------------+
 *
 * Each cell 118 x 58, the cells sharing their edge line; sizes and colours
 * measured on the stock screen. On LVGL's top layer, over the screen and
 * its popups. A tap on a cell calls the app with its index (to select it);
 * the box hides itself @ms after the last ui_level_box_show(). */
#ifndef UI_LEVEL_BOX_H
#define UI_LEVEL_BOX_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_LEVEL_BOX_MAX 2

struct ui_level_item {
    const char *name;                   /* "AF GAIN" */
    int percent;                        /* 0..100 */
};

typedef void (*ui_level_tap_cb)(int item);

/* shows @n items (top to bottom), @selected in blue; again with new values
 * while shown: updated, the time restarts. @tapped may be 0. */
void ui_level_box_show(const struct ui_level_item *items, int n, int selected,
                       uint32_t ms, ui_level_tap_cb tapped);
void ui_level_box_hide(void);
bool ui_level_box_is_open(void);

#endif
