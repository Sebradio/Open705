/* Vintage Kenwood TS-990S inspired analog galvanometer S-meter widget (ts990_meter.c).
 *
 * Supports two pre-baked RGB565 sizes (zero FPU, fast blit + vector needle):
 *   - Compact (216 x 84): beside frequency, above the spectrum/waterfall
 *   - Large   (456 x 136): full-width vintage meter when scope is hidden
 *
 * Themes: TS990_THEME_IVORY (warm cream TS-990S), TS990_THEME_AMBER (vintage lamps),
 *         TS990_THEME_NIGHT (dark night dial).
 * Needles: TS990_NEEDLE_BLACK_RED, TS990_NEEDLE_BLACK, TS990_NEEDLE_RED. */
#ifndef UI_TS990_METER_H
#define UI_TS990_METER_H

#include "lvgl.h"
#include "meter.h"

#define UI_TS990_COMPACT_W 216
#define UI_TS990_COMPACT_H 84
#define UI_TS990_LARGE_W   456
#define UI_TS990_LARGE_H   136

enum ui_ts990_theme {
    TS990_THEME_IVORY = 0,
    TS990_THEME_AMBER = 1,
    TS990_THEME_NIGHT = 2,
    TS990_THEME_N     = 3,
};

enum ui_ts990_needle {
    TS990_NEEDLE_BLACK_RED = 0,
    TS990_NEEDLE_BLACK     = 1,
    TS990_NEEDLE_RED       = 2,
    TS990_NEEDLE_N         = 3,
};

lv_obj_t *ui_ts990_meter_create(lv_obj_t *parent, int x, int y, int large);
void ui_ts990_meter_set_style(lv_obj_t *o, int theme, int needle);
void ui_ts990_meter_set(lv_obj_t *o, const struct ui_meter *m);

#endif /* UI_TS990_METER_H */
