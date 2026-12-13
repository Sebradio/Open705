/* The BATTERY page (battery_ui.c), SET > Battery: charging while on
 * (drivers/charger.c) and what the charger measures.
 *
 *                           BATTERY
 *   Charging (Power ON)   [ OFF | ON ]
 *   State         Charging (fast)
 *   Battery       6.91 V
 *   Charge        192 mA  (set 192 mA)
 *   Discharge     0 mA
 *   Source        11.6 V  450 mA
 *   Source Kind   1.5 A charger (1500 mA)
 *                                               [ return ]
 *
 * OFF / ON is stock's SET > Function > Charging (Power ON), kept in the
 * settings. The charger's ADC counts 64 mA (charge) and 256 mA
 * (discharge) a step: less shows as 0. */
#ifndef BATTERY_UI_H
#define BATTERY_UI_H

#include "lvgl.h"

/* the page's contents in @root (under its title bar, @top high); @exit is
 * called by the return key */
void battery_ui_build(lv_obj_t *root, int top, void (*exit)(void));
void battery_ui_update(void);           /* often, while it is open */
void battery_ui_closed(void);           /* @root deleted */

#endif
