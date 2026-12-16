/* A chip: a short text in a small rounded box (chip.c). The status tags
 * (P.AMP1, NB...), the band and mode, the filter, the VFO letter. */
#ifndef UI_CHIP_H
#define UI_CHIP_H

#include "lvgl.h"

enum ui_chip_look {
    UI_CHIP_OFF,                        /* faint text, faint outline: a function that is off */
    UI_CHIP_ON,                         /* white text, outline: on */
    UI_CHIP_CYAN,                       /* dark text on cyan: the active VFO */
    UI_CHIP_GREEN,                      /* dark text on green: band and mode */
    UI_CHIP_OUTLINE,                    /* cyan text, cyan outline: the filter */
    UI_CHIP_GREY,                       /* dark text on grey: the other VFO's letter */
    UI_CHIP_KEY,                        /* white text on a raised grey key (ui_tile_style): the filter */
    UI_CHIP_KEY_ON,                     /* white text on a raised blue key: the mode */
};

/* A chip at x, y, @w wide (0: as wide as the text plus padding) and @h high */
lv_obj_t *ui_chip_create(lv_obj_t *parent, const lv_font_t *font, int x, int y, int w, int h,
                         const char *text);
void ui_chip_set_look(lv_obj_t *chip, enum ui_chip_look look);
void ui_chip_set_text(lv_obj_t *chip, const char *text);   /* only if it changed */

#endif
