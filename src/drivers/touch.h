/* The touch panel (touch.c) */
#ifndef TOUCH_H
#define TOUCH_H

void touch_start(void);
enum touch {
    TOUCH_NONE,                         /* not pressed */
    TOUCH_UNSTEADY,                     /* pressed, the readings disagree (pressing, lifting) */
    TOUCH_AT,                           /* pressed, at *x, *y (raw, 12 bits) */
};
int touch_read(unsigned *x, unsigned *y);  /* one task reads it */

/* The stock firmware's calibration: raw values at four crosses, in its
 * EEPROM's order (docs/ic705/BOARD.md). touch_calibrate() reads the
 * radio's from the EEPROM, or keeps the stock defaults; 1 if the radio's. */
#define TOUCH_CAL_ADDR 0x3FF30          /* in the EEPROM, then its tag */
int touch_calibrate(void);
/* raw (touch_read()) to pixels, 0..479 and 0..271, as the stock firmware */
void touch_pixel(unsigned x, unsigned y, unsigned *px, unsigned *py);

/* for checking the panel on the radio ("md"): reads with the pen down,
 * dropped as spread out or as moved, and taken; the last spread seen */
struct touch_debug {
    unsigned pressed, spread, moved, at;
    unsigned x_lo, x_hi, y_lo, y_hi;
};
extern struct touch_debug touch_debug;

#endif
