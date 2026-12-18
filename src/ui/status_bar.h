/* The status bar along the top of the main screen (status_bar.c), laid
 * out as the stock screen's:
 *
 *   TX [62] DC        gps wifi bt phones stereo       usb sd  12:34
 *
 * "TX" always, in a frame: red receiving, white on red transmitting,
 * grey where the radio may not transmit (tx_ok 0: the band, the
 * battery, who we are not set). The battery: its
 * charge in it, a percentage or four bars (SET > Battery), a bolt while
 * it charges; amber at 15 % and under, red at 5 % and under (blinking:
 * batt_dim every other half second); a red cross with no battery. After
 * it in a place of its own, the source: "DC" or "USB", nothing on the
 * battery alone.
 *
 * The icons are drawn shapes. Their colours, one rule for the whole bar
 * (approved 2026-12-18): white working, grey on but not working yet
 * (searching, joining, nothing connected), nothing at all when off or
 * absent; amber and red only for what wants the user's eye (a low
 * battery, a weak Wi-Fi signal; an empty battery, a failure). TX keeps
 * its red frame. phones: headphones in the [SP] jack (the speaker is
 * off); stereo: WFM's stereo pilot (two rings). The functions' tags (P.AMP1, NB...) and
 * the VFO are the layout's labels now, not the bar's. */
#ifndef UI_STATUS_BAR_H
#define UI_STATUS_BAR_H

#include <stdbool.h>
#include "lvgl.h"

#define UI_STATUS_HEIGHT 22                  /* its height */

struct ui_status {
    bool tx;                            /* transmitting */
    bool tx_ok;                         /* a transmission would start here (radio_tx_possible) */
    int batt_pct;                       /* the battery's charge, 0..100; < 0 unknown */
    bool batt_none;                     /* no battery */
    bool batt_charging;
    bool batt_bars;                     /* bars, not the percentage */
    bool batt_dim;                      /* blinking: drawn faint now */
    enum { UI_PWR_BATTERY, UI_PWR_USB, UI_PWR_DC } power;
    int minutes;                        /* the clock: minutes of the day, local time; < 0 unknown */
    enum { UI_GPS_OFF, UI_GPS_NO_FIX, UI_GPS_FIX } gps;
    enum { UI_WIFI_OFF, UI_WIFI_JOINING, UI_WIFI_CONNECTED, UI_WIFI_FAILED } wifi;
    unsigned char wifi_bars;            /* connected: the signal, 1-3 arcs */
    enum { UI_BT_OFF, UI_BT_ON, UI_BT_CONNECTED } bt;
    enum { UI_USB_NONE, UI_USB_ATTACHING, UI_USB_CONNECTED } usb;
    enum { UI_SD_NONE, UI_SD_OK, UI_SD_BUSY, UI_SD_ERROR } sd;
    bool phones;                        /* headphones in */
    bool stereo;                        /* WFM stereo */
};

lv_obj_t *ui_status_bar_create(lv_obj_t *parent);
/* Show @s; only what changed is redrawn */
void ui_status_bar_set(lv_obj_t *bar, const struct ui_status *s);

#endif
