/* The status bar along the top of the main screen (status_bar.c):
 *
 *   [VFO A] [P.AMP1] [NB] [NR] [ATT] [AGC M] [SPLIT]     • GPS  13.8V  12:34
 *
 * The tags are chips: lit when the function is on, faint when off. */
#ifndef UI_STATUS_BAR_H
#define UI_STATUS_BAR_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_STATUS_HEIGHT 22                  /* its height */

enum ui_tag { UI_TAG_PREAMP, UI_TAG_NB, UI_TAG_NR, UI_TAG_ATT, UI_TAG_AGC, UI_TAG_SPLIT,
              UI_TAG_COUNT };

struct ui_status {
    char vfo;                           /* 'A' or 'B'; 0 for memory mode */
    unsigned memory;                    /* the channel in memory mode */
    const char *tag[UI_TAG_COUNT];      /* each tag's text ("P.AMP1", "AGC M") */
    bool on[UI_TAG_COUNT];
    int volts_x10;                      /* supply; < 0 unknown */
    int minutes;                        /* the clock: minutes of the day, local time; < 0 unknown */
    bool gps;                           /* a position fix */
};

lv_obj_t *ui_status_bar_create(lv_obj_t *parent);
/* Show @s; only what changed is redrawn */
void ui_status_bar_set(lv_obj_t *bar, const struct ui_status *s);

#endif
