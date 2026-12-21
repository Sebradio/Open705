/* Graphical SWR Curve Analyzer (MENU > SWR, swr_ui.c).
 *
 * Sweeps N points (5/9/13/17) at STEP (10 kHz .. 1 MHz) around the current
 * VFO frequency using brief 10% low-power carrier pulses (with full PA
 * foldback/current protection active), plots calibrated SWR (1.0 .. 3.5+),
 * and highlights the minimum SWR & resonant frequency. */
#ifndef APP_SWR_UI_H
#define APP_SWR_UI_H

#include "lvgl.h"

void swr_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void));
void swr_ui_update(void);
void swr_ui_closed(void);

#endif
