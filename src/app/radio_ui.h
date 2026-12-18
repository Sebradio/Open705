/* The radio's screens and what the controls do (radio_ui.c): the bridge
 * between the radio (drivers/radio.c) and the widgets (src/ui). In the gui
 * task, like every LVGL call. */
#ifndef RADIO_UI_H
#define RADIO_UI_H

#include <stdint.h>
#include "input.h"

#define RADIO_UI_START_HZ 102100000     /* with no station saved */

/* the station to start on: the one saved (SETTINGS.BIN) if the radio
 * covers it, else RADIO_UI_START_HZ; shown until the receiver is up. Any
 * task. */
uint32_t radio_ui_start_hz(void);
int radio_ui_start_mode(void);          /* ... and its mode (RADIO_*) */
/* the band key (ui/band_popup.h) whose range @hz is in; GENE outside them */
int radio_ui_band_key(uint32_t hz);
struct settings;
/* what the radio is on, into @s: as the station to start on, and as the
 * band key's place to go back to. Any task. */
void radio_ui_remember(struct settings *s);
/* the CW keyer's settings (radio_key, drivers/radio.h) into the saved
 * settings, all of them (keyer_saved) */
void radio_ui_keyer_save(void);

void radio_ui_create(void);             /* the main screen, built-in layout, not shown */
/* "ui warn" (ui_cmd.c): the PA protection's bubble for five seconds with
 * made-up figures, to see it without transmitting */
extern volatile int radio_ui_warn_test;
/* Builds the main screen from a layout file's @text (0: the built-in one)
 * and puts it in place of the old one; @result says what came of it.
 * 0 if done; on a mistake the old screen stays, and the screen says why. */
int radio_ui_layout(const char *text, char *result, int size);
void radio_ui_show(void);               /* load it */
int radio_ui_shown(void);
/* An input event: tuning, volume, MULTI, the soft keys' popups.
 * Returns 1 if it was used. */
int radio_ui_input(const struct input_event *e);
void radio_ui_update(void);             /* every 100 ms: the radio's state onto the screen */
void radio_ui_demo(int on);             /* made-up scope lines and spots, for screenshots */

#endif
