/* The look of the radio's screens: colours, fonts, the panel style
 * (theme.c). Every widget in src/ui takes its colours and fonts from here,
 * so the look changes in one place.
 *
 * The design is "D" (docs: ai repo ic-705/notes, the UI mock-ups): dark
 * blue-grey panels with a lighter top edge, cyan for what is on, amber for
 * what is being adjusted, green for the band and mode, red for limits. */
#ifndef UI_THEME_H
#define UI_THEME_H

#include <stdbool.h>
#include "lvgl.h"

/* colours, 0xRRGGBB */
#define UI_BG0      0x06090E            /* screen, bottom of its gradient */
#define UI_BG1      0x101620            /* screen, top */
#define UI_PANEL    0x111721            /* panels */
#define UI_PANEL_HI 0x1B2230            /* panels, top of their gradient */
#define UI_KEY      0x161E2A            /* soft keys and tiles */
#define UI_KEY_HI   0x222C3C
#define UI_EDGE     0x2C3A4C            /* panel borders */
#define UI_EDGE_DIM 0x1E2632            /* borders of things that are off */
#define UI_FG       0xECF0F5            /* text */
#define UI_DIM      0x788494            /* labels, secondary text */
#define UI_FAINT    0x404A5A            /* off, unavailable */
#define UI_CYAN     0x40CEEC            /* on, selected */
#define UI_AMBER    0xFFB840            /* being adjusted; the Hz digits */
#define UI_GREEN    0x60DC8C            /* band and mode; good */
#define UI_RED      0xF45048            /* over S9, the tuning marker, TX */
#define UI_VIOLET   0x9678FF            /* data segments, data spots */

/* fonts (src/ui/fonts, made by tools/mkfonts.sh from Montserrat) */
LV_FONT_DECLARE(ui_font_semi_10)        /* the bar meter's figures */
LV_FONT_DECLARE(ui_font_semi_12)        /* the smallest: scales, captions, tags */
LV_FONT_DECLARE(ui_font_semi_14)        /* secondary text */
LV_FONT_DECLARE(ui_font_bold_16)        /* values, chips, tile names */
LV_FONT_DECLARE(ui_font_bold_18)        /* titles */
LV_FONT_DECLARE(ui_font_bold_28)        /* the caller's callsign on the call card */
LV_FONT_DECLARE(ui_font_freq_60)        /* digits and '.', all digits one width */
LV_FONT_DECLARE(ui_font_freq_36)

static inline lv_color_t ui_c(uint32_t rgb) { return lv_color_hex(rgb); }

/* A bare object: no theme styles, no scrolling, not clickable. Every
 * widget is built from these, so nothing of LVGL's default theme shows. */
lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h);
/* A label with the given font and colour (text copied) */
lv_obj_t *ui_text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, const char *text);
/* A panel: rounded, vertical gradient from @top to @fill, 1 px @edge */
void ui_panel_style(lv_obj_t *o, int radius, uint32_t fill, uint32_t top, uint32_t edge);
/* The screen's background gradient */
void ui_screen_style(lv_obj_t *scr);

/* Tiles: the buttons of the popups (modes, filters, MULTI items), the
 * soft keys and the mode and filter chips. Raised, as the stock keys: lit
 * from above (a gradient, a light line along the top that follows the
 * rounded corners), a dark edge. Text on any of them is white (UI_FG). */
enum ui_tile_look {
    UI_TILE_NORMAL,                     /* grey */
    UI_TILE_CYAN,                       /* the current choice: blue */
    UI_TILE_AMBER,                      /* being adjusted */
    UI_TILE_OFF,                        /* not available: flatter, darker */
};
#define UI_TILE_RADIUS 7
void ui_tile_style(lv_obj_t *o, enum ui_tile_look look);

#endif
