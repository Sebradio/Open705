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
 * Its size: the layout gives the normal top and height and the top when
 * enlarged (EXPD, the bottom stays); in either, the spectrum and the
 * waterfall share the rows between the header and the axis, or one of
 * them has them all (ui_scope_set_view).
 *
 * There is one scope: its pixel buffers are static (about 300 KB, for the
 * tallest picture). */
#ifndef UI_SCOPE_H
#define UI_SCOPE_H

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#define UI_SCOPE_HEAD_H  14             /* the header strip */
#define UI_SCOPE_AXIS_H  16             /* the frequency labels */
#define UI_SCOPE_HEIGHT  117            /* the height when the layout gives none */
#define UI_SCOPE_ROWS_MAX 160           /* the most rows a picture can have */
#define UI_SCOPE_SPOTS   8

enum ui_scope_show { UI_SCOPE_BOTH, UI_SCOPE_SPECTRUM, UI_SCOPE_WATERFALL, UI_SCOPE_SHOWS };

struct ui_scope_cfg {
    uint8_t wf_pal;                     /* 0 Icom Blue, 1 Fire, 2 Rainbow, 3 Green, 4 Amber, 5 Mono */
    uint8_t spec_col;                   /* 0 Icom Grey, 1 Cyan, 2 Green, 3 Amber, 4 Blue, 5 White */
    uint8_t spec_line;                  /* 0 Filled, 1 Line only */
    uint8_t peak_off;                   /* 0 Peak Hold ON, 1 OFF */
    uint8_t wf_speed;                   /* 0 Fast, 1 Mid, 2 Slow */
    int8_t  ref_db;                     /* -20..+20 dB visual offset */
    uint8_t wf_ratio;                   /* 0 50/50, 1 30/70 (Big WF), 2 70/30 (Big Spec) */
};

struct ui_spot {                        /* a label over a signal */
    uint32_t hz;
    const char *text;                   /* copied */
    uint32_t colour;
};

lv_obj_t *ui_scope_create(lv_obj_t *parent, int y);
/* Where it goes: top @y and height @h normally, top @expd_y enlarged
 * (the same bottom); @expd_y 0: no larger size */
void ui_scope_set_geometry(lv_obj_t *scope, int y, int h, int expd_y);
/* Enlarged or not, and which pictures */
void ui_scope_set_view(lv_obj_t *scope, bool expd, enum ui_scope_show show);
/* Colours, waterfall palette, speed, peak hold, REF offset, ratio */
void ui_scope_set_config(lv_obj_t *scope, const struct ui_scope_cfg *cfg);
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
