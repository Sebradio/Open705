/* The status bar along the top of the main screen (status_bar.c):
 *
 *   [VFO A] [P.AMP1] [NB] [NR] [ATT] [AGC M] [SPLIT]   gps wifi usb sd  13.8V  12:34
 *
 * The tags are chips: lit when the function is on, faint when off. The four
 * icons are drawn shapes, coloured by state: grey off, amber on the way,
 * green working, red failed. */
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
    enum { UI_GPS_OFF, UI_GPS_NO_FIX, UI_GPS_FIX } gps;
    enum { UI_WIFI_OFF, UI_WIFI_JOINING, UI_WIFI_CONNECTED, UI_WIFI_FAILED } wifi;
    unsigned char wifi_bars;            /* connected: the signal, 1-3 arcs */
    enum { UI_USB_NONE, UI_USB_ATTACHING, UI_USB_CONNECTED } usb;
    enum { UI_SD_NONE, UI_SD_OK, UI_SD_BUSY, UI_SD_ERROR } sd;
};

lv_obj_t *ui_status_bar_create(lv_obj_t *parent);
/* Show @s; only what changed is redrawn */
void ui_status_bar_set(lv_obj_t *bar, const struct ui_status *s);

#endif
