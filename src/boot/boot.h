/* BOOT.BIN: what its files share (the remote side is src/remote). */
#ifndef BOOT_H
#define BOOT_H

#include <stdint.h>
#include "board.h"
#include "draw.h"

#define VERSION "0.7"

/* screen.c: the status screen of remote mode */
#define C_BG     RGB(16, 20, 28)
#define C_WHITE  RGB(235, 235, 235)
#define C_GREY   RGB(150, 160, 175)
#define C_ACCENT RGB(255, 200, 60)
#define C_GREEN  RGB(120, 220, 120)
#define C_RED    RGB(255, 90, 90)

void screen_on(void);
void screen_off(void);                  /* the LCD off, if this lit it */
void screen_status(void);
void screen_note(uint16_t colour, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void screen_message(const char *text);  /* the whole screen: one line */

#endif
