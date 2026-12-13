/* The GPS page (gps_ui.c), MENU page 2's GPS tile; after OpenDMR's:
 *
 *                              GPS                           ( 3D FIX )
 *   +-------------------------------+  Grid FN03ab       Sats 6 / 13
 *   |             N                 |  Pos  43.82944°N   79.55396°W
 *   |        .  G06  .              |  Alt  226 m        HDOP 1.2
 *   |    G11   ( )  G17             |  UTC  00:47:39     Local 19:47:39
 *   |  W -----G22--+--G19---- E     |   | | | | | | | | | | | | |
 *   |    G13   ( )  G14             |   SNR bars, strongest first
 *   |          G24                  |   19 12 06 22 14 03 ...
 *   |             S                 |
 *   +-------------------------------+
 *     (=o)       [ HOT ]   [ COLD ]   [ NMEA ]   [ return ]
 *
 * The sky: the zenith in the middle, rings at 60, 30 and 0 degrees up,
 * north up. A satellite is a dot, filled when heard, coloured by how well
 * (red, amber, green, cyan from weak to strong), with a white ring if it
 * is in the position; its system's letter and number beside it. Local is
 * UTC with SET > Time Set's UTC offset. The switch left of the keys
 * (green, its knob right: on) is kept in SETTINGS.BIN; HOT and COLD
 * restart the receiver; NMEA sends every sentence to the log; the last
 * key goes back. */
#ifndef GPS_UI_H
#define GPS_UI_H

#include "lvgl.h"

/* the page's contents in @root (under its title bar, @top high); @exit is
 * called by the return key */
void gps_ui_build(lv_obj_t *root, int top, void (*exit)(void));
void gps_ui_update(void);              /* often, while it is open */
void gps_ui_closed(void);              /* @root deleted */

#endif
