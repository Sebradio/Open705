/* The SPAN popup (span_popup.c), opened by holding the SPAN soft key: the
 * scope's width, any width our FPGA can show (docs/fpga/PLAN.md step 11):
 *
 *   SPAN                                   [CENTER] [ FIX ]
 *   [±2.5k][ ±5k ][±10k ][±25k ][±50k ][±100k]
 *   [±250k][±500k][ ±1M ][±2.5M][ ±5M ][ ±10M ]      (CENTER)
 *   | WIDTH (MULTI)  1-2-5 |  [   FULL    ]  [return]
 *   |      4.700 MHz       |  [ 0-32 MHz ]
 *
 * In FIX the two preset rows give way to the window's edges:
 *
 *   [ START  7.000000 MHz ]  [ STOP  7.300000 MHz ]
 *
 * and a touch on one opens a keypad for it (MHz); ENT sets it. ENT, the
 * keypad's return key, a touch outside or EXIT bring the SPAN popup back.
 *
 * A preset or FULL touched is the span at once; turning MULTI changes the
 * width, in 1-2-5 steps, or (a MULTI push) finely, three digits. The
 * popup stays open until the return key, a touch outside, EXIT or the
 * SPAN key. A preset wider than the radio can show now is greyed out.
 *
 * The app keeps the span and the edges; it calls ui_span_popup_refresh()
 * when they change. */
#ifndef UI_SPAN_POPUP_H
#define UI_SPAN_POPUP_H
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#define UI_SPAN_PRESETS 12

struct ui_span_view {
    int khz;                            /* the span across, kHz */
    int max_khz;                        /* the widest there is now */
    bool fix;                           /* FIX, else CENTER */
    uint32_t lo, hi;                    /* FIX: the window's edges, Hz */
};

struct ui_span_cbs {
    void (*span)(int khz);              /* a preset, FULL, or MULTI turned */
    void (*fix)(bool on);               /* CENTER / FIX */
    void (*edge)(int which, uint32_t hz);       /* 0 START, 1 STOP, from the keypad */
};

/* @presets: UI_SPAN_PRESETS spans, kHz across; @full: FULL's */
void ui_span_popup_open(const int *presets, int full, const struct ui_span_view *v,
                        const struct ui_span_cbs *cbs);
void ui_span_popup_refresh(const struct ui_span_view *v);
bool ui_span_popup_is_open(void);
void ui_span_popup_turn(int steps);     /* the MULTI knob */
void ui_span_popup_push(void);          /* MULTI pressed: 1-2-5 or fine */

/* The next width from @khz, @steps on (1-2-5, or fine: a step in the
 * third digit), held to 1 .. @max */
int ui_span_step(int khz, int steps, bool fine, int max);

#endif
