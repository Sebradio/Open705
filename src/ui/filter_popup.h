/* The filter popup (filter_popup.c), opened by the filter chip or the
 * FILTER key: the receive filter of the mode the radio is in, its width,
 * twin PBT and shape, and a picture of its response:
 *
 *   FILTER  USB                              70CM  433.500.000
 *   +---------------------------+  WIDTH [-] [ 2.4k ] [+]
 *   |  500        2700          |  PBT1  [-] [ +200 ] [+]
 *   |  /~~~~~~~~~~~\            |  PBT2  [-] [    0 ] [+]
 *   | |:           :|           |  SHAPE [SHARP] [SOFT]
 *   |_|:___________:|___________|
 *   0  1k  2k  3k  4k  5k  6k
 *   [5.0k][4.0k][3.0k][2.4k][1.8k] [PBT CLR]        [return]
 *
 * The graph: the response in dB (0 to -60) across the mode's audio range,
 * from the DSP's own low-pass (its coefficients, as the DSP makes them);
 * the carrier (amber), with the PBT turned the edges at PBT 0 (dotted),
 * the edges in Hz. The twin PBT as stock's: each moves one of two filters
 * of the width, what passes is where they overlap. A preset sets the
 * width only; - and + step a row, and MULTI turns the row last touched
 * (its value framed amber); a MULTI push goes to the next. PBT CLR: both
 * to 0. What the mode does not have is left out (AM, FM: no PBT; FM: the
 * presets only); what the DSP program cannot do is greyed out.
 *
 * The app keeps the filter; @set gets what was touched, and the app calls
 * ui_filter_popup_refresh() with the filter as it now is. */
#ifndef UI_FILTER_POPUP_H
#define UI_FILTER_POPUP_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_FILTER_PRESETS 5

struct ui_filter_view {
    const char *mode;                   /* "USB" */
    int hz;                             /* the width, Hz */
    int pbt[2];                         /* PBT1, PBT2, Hz */
    bool soft;                          /* the shape: SOFT, else SHARP */
    int lo, hi;                         /* the passband as it is, Hz (audio; AM, FM about the carrier) */
    int lo0, hi0;                       /* ... and with the PBT at 0 */
    int min_hz, max_hz, step_hz;        /* the width's range; step 0: the presets only */
    int pbt_max, pbt_step;              /* each PBT +-; 0: none */
    bool shape;                         /* SHARP / SOFT can be chosen */
    int presets;                        /* their number */
    int preset[UI_FILTER_PRESETS];      /* Hz, widest first */
    int axis_lo, axis_hi;               /* the graph's range, Hz */
};

struct ui_filter_cbs {
    void (*set)(int hz, int pbt1, int pbt2, bool soft);
};

void ui_filter_popup_open(const struct ui_filter_view *v, const char *where,
                          const struct ui_filter_cbs *cbs);
void ui_filter_popup_refresh(const struct ui_filter_view *v);
bool ui_filter_popup_is_open(void);
void ui_filter_popup_turn(int steps);   /* the MULTI knob: the width or a PBT */
void ui_filter_popup_push(void);        /* MULTI pressed: the next of them */

#endif
