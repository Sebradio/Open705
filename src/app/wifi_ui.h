/* The WLAN SET page (wifi_ui.c), SET > WLAN Set: Wi-Fi as a station
 * (wifi.h).
 *
 *                           WLAN SET
 *   WLAN          [ OFF | ON ]
 *   Status        Connected  -52 dBm
 *   SSID          MyHome                       [ SCAN ]
 *   Password      ********                     [ EDIT ]
 *   IP Address    192.168.1.57 (DHCP)
 *   MAC Address   00:90:c7:16:9d:00
 *   joined MyHome                               [ return ]
 *
 * OFF / ON is the switch, kept in WIFI.TXT. SCAN lists the networks
 * heard, strongest first, a lock on those with a password: one touched
 * asks for its password on the keyboard (none for an open one) and is
 * joined. EDIT asks for the password again; a touch on the SSID types a
 * network's name (a hidden one). The bottom line is the last thing that
 * happened. EXIT closes the list or the keyboard first. */
#ifndef WIFI_UI_H
#define WIFI_UI_H

#include "lvgl.h"

/* the page's contents in @root (under its title bar, @top high); @exit is
 * called by the return key */
void wifi_ui_build(lv_obj_t *root, int top, void (*exit)(void));
void wifi_ui_update(void);              /* often, while it is open */
void wifi_ui_closed(void);              /* @root deleted */
int wifi_ui_back(void);                 /* EXIT: 1 if it closed the list or the keyboard */

#endif
