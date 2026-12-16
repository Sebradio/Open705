/* The status bar along the top of the main screen (status_bar.c), laid
 * out as the stock screen's:
 *
 *   TX 8.2V           gps wifi bt                     usb sd  12:34
 *
 * "TX", red in a red frame as stock's, while transmitting; its place
 * stays while receiving, so the supply does not move.
 *
 * The icons are drawn shapes, coloured by state: grey off, amber on the
 * way, green working, red failed. The functions' tags (P.AMP1, NB...) and
 * the VFO are the layout's labels now, not the bar's. */
#ifndef UI_STATUS_BAR_H
#define UI_STATUS_BAR_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_STATUS_HEIGHT 22                  /* its height */

struct ui_status {
    bool tx;                            /* transmitting */
    int volts_x10;                      /* supply; < 0 unknown */
    int minutes;                        /* the clock: minutes of the day, local time; < 0 unknown */
    enum { UI_GPS_OFF, UI_GPS_NO_FIX, UI_GPS_FIX } gps;
    enum { UI_WIFI_OFF, UI_WIFI_JOINING, UI_WIFI_CONNECTED, UI_WIFI_FAILED } wifi;
    unsigned char wifi_bars;            /* connected: the signal, 1-3 arcs */
    enum { UI_BT_OFF, UI_BT_ON, UI_BT_CONNECTED } bt;
    enum { UI_USB_NONE, UI_USB_ATTACHING, UI_USB_CONNECTED } usb;
    enum { UI_SD_NONE, UI_SD_OK, UI_SD_BUSY, UI_SD_ERROR } sd;
};

lv_obj_t *ui_status_bar_create(lv_obj_t *parent);
/* Show @s; only what changed is redrawn */
void ui_status_bar_set(lv_obj_t *bar, const struct ui_status *s);

#endif
