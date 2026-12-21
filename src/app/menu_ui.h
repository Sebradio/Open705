/* The MENU and QUICK MENU pages (menu_ui.c), laid out as the stock radio's.
 *
 *   MENU key    the MENU screen: two pages of ten tiles, as stock
 *                 1: SCOPE AUDIO VOICE METER SWR / MEMORY SCAN MPAD RECORD SET
 *                 2: DV MEMORY CS CD DV A-RPLY DV GW / PICTURE GPS DTMF PRESET SET
 *               MENU again: the other page; the page numbers too. A tile
 *               not there yet is dim and says so when touched. CD is the
 *               RX HISTORY (call_ui.h); SET the SET list.
 *   SET         stock's thirteen groups, four rows a page, the up / down /
 *               return column at the right; the main dial moves the choice
 *   QUICK key   the QUICK MENU: a list of what this mode offers
 *   EXIT        back a page; from the top, closed
 *
 * Pages change at the next update, never in a touch's own handler (LVGL
 * still uses the object touched). */
#ifndef MENU_UI_H
#define MENU_UI_H

#include "input.h"

void menu_ui_open(void);                /* the MENU key */
void menu_ui_quick(void);               /* the QUICK key */
void menu_ui_open_mem(void);            /* KEY_MIC_VM: open MEMORY */
void menu_ui_open_scan(void);           /* KEY_SCAN: open SCAN */
void menu_ui_open_mpad(void);           /* KEY_MPAD: open MPAD */
void menu_ui_open_dvgw(void);           /* MODE -> MMDVM: open dedicated MMDVM mode */
void menu_ui_open_aprs(void);           /* Open full-screen APRS OSM map & station list */
void menu_ui_open_acars(void);          /* Open full-screen ACARS / VDL2 monitor & map */
void menu_ui_open_meshcore(void);       /* Open full-screen MeshCore Companion Wi-Fi UI */
int menu_ui_is_open(void);
/* the keys and dials while a page is open: 1 if taken */
int menu_ui_input(const struct input_event *e);
/* often (radio_ui_update); @dv: the radio in a digital voice mode */
void menu_ui_update(int dv);
/* a short note in the middle of the screen, ~1.5 s ("not yet") */
void menu_ui_note(const char *text);
/* the same with its frame in @colour (UI_AMBER, UI_RED: a warning) */
void menu_ui_note_in(const char *text, uint32_t colour);
/* SET > My Station: what @mode would send that is not set ("MY CALL",
 * "DMR ID" ...), 0 if nothing (drivers/radio.c radio_tx_check) */
const char *menu_ui_tx_missing(int mode);

#endif
