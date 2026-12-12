/* The spectrum scope and waterfall (scope.c), in the stock IC-705's look:
 *
 *   header     [PEAK]      SPECTRUM SCOPE      [CENTER]  Grid 50k/10dB
 *   spectrum   black, a 10 x 6 grey grid (10 dB a row), the sweep as a
 *              light grey fill, the peak hold as an orange line; the
 *              window's edges in the top corners ("-250k" / "+250k" on
 *              the station, the frequencies in FIX)
 *   waterfall  blue, signals light blue -> cyan -> white; newest on top
 *   axis       the frequency at each grid line, MHz
 *
 * The station is a white line through the spectrum and the waterfall
 * (green and dashed in FIX, as stock). The peak hold keeps each column's
 * highest level for about 3 s, then lets it sink slowly.
 *
 * The data are lines of levels 0..255 (0 = bottom of the scale) across
 * the window; where they come from (the main DSP) is not this widget's
 * business. Until the first line, "NO SCOPE DATA" shows.
 *
 * There is one scope: its pixel buffers are static (about 100 KB). */
#ifndef UI_SCOPE_H
#define UI_SCOPE_H

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#define UI_SCOPE_HEAD_H  14             /* the header strip */
#define UI_SCOPE_SPEC_H  50             /* the spectrum's height */
#define UI_SCOPE_WF_H    37             /* the waterfall's */
#define UI_SCOPE_AXIS_H  16             /* the frequency labels */
#define UI_SCOPE_HEIGHT (UI_SCOPE_HEAD_H + UI_SCOPE_SPEC_H + UI_SCOPE_WF_H + UI_SCOPE_AXIS_H)
#define UI_SCOPE_SPOTS   8

struct ui_spot {                        /* a label over a signal */
    uint32_t hz;
    const char *text;                   /* copied */
    uint32_t colour;
};

lv_obj_t *ui_scope_create(lv_obj_t *parent, int y);
/* What the width shows: the window's centre and span, Hz; @fixed: FIX
 * (the corners show the edge frequencies), else CENTER */
void ui_scope_set_span(lv_obj_t *scope, uint32_t centre, uint32_t span, bool fixed);
/* The station's frequency: the marker */
void ui_scope_set_tuning(lv_obj_t *scope, uint32_t hz);
void ui_scope_set_spots(lv_obj_t *scope, const struct ui_spot *spots, int n);
/* a touch on the header's CENTER / FIX chip calls @cb */
void ui_scope_on_mode_tap(lv_obj_t *scope, void (*cb)(void));
/* A new line of @n levels across the window (any n; resampled to the width) */
void ui_scope_push(lv_obj_t *scope, const uint8_t *levels, int n);
/* Back to "no data": clears both pictures and the peak hold, shows @note
 * (0: "NO SCOPE DATA") */
void ui_scope_clear(lv_obj_t *scope, const char *note);

#endif
