/* The frequency display (freq.c):  0 14.100 .00
 *
 * MHz and kHz in large digits, 100 and 10 Hz in smaller amber ones; leading zeros
 * of the MHz part dim (every frequency shows three MHz digits, so digits
 * never move); a small triangle over the digit the tuning step moves
 * (its highest digit for steps such as 8.33 kHz). */
#ifndef UI_FREQ_H
#define UI_FREQ_H

#include <stdint.h>
#include "lvgl.h"

lv_obj_t *ui_freq_create(lv_obj_t *parent, int x, int y);
void ui_freq_set(lv_obj_t *f, uint32_t hz);
/* the tuning step, 10 Hz .. 1 MHz; 0 (or under 10 Hz) hides the mark */
void ui_freq_set_step(lv_obj_t *f, uint32_t step_hz);
/* how far the MHz digits reach from the left edge, in pixels (a touch
 * there opens the band popup: radio_ui.c) */
int ui_freq_mhz_width(lv_obj_t *f);
/* ... and the kHz digits, from there to this (a touch: TS on/off, held:
 * the TS popup) */
int ui_freq_khz_end(lv_obj_t *f);

/* The step mark alone, for another frequency line (the one-line EXPD
 * frequency, radio_ui.c): a triangle pointing down, in the digits' colour, UI_FREQ_MARK_W x
 * UI_FREQ_MARK_H, at 0, 0 until placed */
#define UI_FREQ_MARK_W 9
#define UI_FREQ_MARK_H 5
#define UI_FREQ_MARK_GAP 3              /* between it and the digit's top */
lv_obj_t *ui_freq_mark_create(lv_obj_t *parent);
/* the x of digit @c's middle as drawn, from the start of its cell */
int ui_freq_digit_middle(const lv_font_t *font, char c);
/* the y of a digit's top in a label of @font */
int ui_freq_digit_top(const lv_font_t *font);

#endif
