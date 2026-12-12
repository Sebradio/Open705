/* The status screen of remote mode:
 *
 *   IC-705  SD boot
 *   ------------------------------
 *   USB:     the port is open
 *   Host:    address 5, 40 requests, 2 bus resets
 *   Serial:  1200 bytes in, 9000 bytes out
 *   Card:    SDHC, FAT32
 *
 *   the last thing that happened (a note), or what went wrong
 *
 *   POWER: hold 1 s to switch off
 *
 * Until screen_on() nothing is drawn; a note is kept for then. */
#include <stdarg.h>
#include "boot.h"
#include "lcd.h"
#include "lib.h"
#include "remote.h"
#include "usb.h"

#define X        32
#define Y_USB    80
#define Y_HOST   100
#define Y_SERIAL 120
#define Y_CARD   140
#define Y_NOTE   176
#define COLUMNS  52                     /* characters on a line */

static int lit;
static char note[COLUMNS + 4];
static uint16_t note_colour = C_GREY;

/* a line of text, the rest of the line cleared */
static void line(int y, uint16_t colour, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static void line(int y, uint16_t colour, const char *fmt, ...)
{
    char s[COLUMNS + 1];
    va_list ap;
    int n;

    if (!lit)
        return;
    va_start(ap, fmt);
    n = vformat(s, sizeof s, fmt, ap);
    va_end(ap);
    if (n > COLUMNS)
        n = COLUMNS;
    draw_text(s, X, y, 1, colour, C_BG);
    draw_fill(X + 8 * n, y, LCD_W - X - 8 * n, 16, C_BG);
}

void screen_status(void)
{
    const struct usb_stats *st = usb_stats();
    enum usb_state s = usb_state();

    line(Y_USB, s == USB_OPEN ? C_GREEN : s >= USB_ATTACHED ? C_ACCENT : C_GREY,
         "USB:     %s", usb_state_name(s));
    line(Y_HOST, C_GREY, "Host:    address %u, %lu requests, %lu bus resets",
         st->address, st->setups, st->resets);
    line(Y_SERIAL, C_GREY, "Serial:  %lu bytes in, %lu bytes out", st->rx, st->tx);
    line(Y_CARD, C_GREY, "Card:    %s", card_info);
    line(Y_NOTE, note_colour, "%s", note);
}

void screen_note(uint16_t colour, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vformat(note, sizeof note, fmt, ap);
    va_end(ap);
    note_colour = colour;
    line(Y_NOTE, colour, "%s", note);
}

void screen_on(void)
{
    if (lit)
        return;
    draw_fill(0, 0, LCD_W, LCD_H, C_BG);
    draw_text("IC-705  SD boot", X, 24, 2, C_WHITE, C_BG);
    draw_fill(X, 62, LCD_W - 2 * X, 2, C_GREY);
    draw_text("POWER: hold 1 s to switch off", X, 244, 1, C_GREY, C_BG);
    lcd_on((const void *)FB);
    lit = 1;
    screen_status();
}

void screen_off(void)
{
    if (!lit)
        return;
    lcd_off();
    lit = 0;
}

void screen_message(const char *text)
{
    int n = 0;

    while (text[n])
        n++;
    draw_fill(0, 0, LCD_W, LCD_H, C_BG);
    draw_text(text, (LCD_W - n * 16) / 2, (LCD_H - 32) / 2, 2, C_WHITE, C_BG);
}
