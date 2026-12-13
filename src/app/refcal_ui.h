/* The REF ADJUST page (refcal_ui.c), SET > Function > REF Adjust: the
 * reference oscillator's calibration against a time station (refcal.h).
 *
 *                           REF ADJUST
 *   +-----------------------------+  Station  CHU 7.850
 *   |  CHU 3.330   ======         |  Offset   +0.214 Hz
 *   |  CHU 7.850   ===========    |  Error    -0.027 ppm
 *   |  CHU 14.670  ===            |  Trim     0FF > 108
 *   |  WWV 2.5     =              |  Saved    108        SNR 31 dB
 *   |  WWV 5       ========       |  Measuring CHU 7.850
 *   |  ...                        |  [==========-------]
 *   +-----------------------------+
 *     [ START ]  [ STOP ]  [ SAVE ]              [ return ]
 *
 * The stations' S-meters from the scan, the one in use cyan, the one
 * being scanned amber. START runs it (the trim is saved when done), STOP
 * stops it and puts the trim back; without a run, the MAIN dial moves the
 * trim by hand and SAVE keeps it. */
#ifndef REFCAL_UI_H
#define REFCAL_UI_H

#include "lvgl.h"

/* the page's contents in @root (under its title bar, @top high); @exit is
 * called by the return key */
void refcal_ui_build(lv_obj_t *root, int top, void (*exit)(void));
void refcal_ui_update(void);            /* often, while it is open */
void refcal_ui_closed(void);            /* @root deleted */
void refcal_ui_dial(int steps);         /* the MAIN dial's detents */

#endif
