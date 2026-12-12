/* The touch panel: a TSC2046-class resistive touch ADC, bit-banged on port 3
 * as the stock firmware does (docs/ic705/IO_MAP.md, BOARD.md):
 *
 *   P3_10 /CS   out        P3_6  DOUT     in
 *   P3_4  DCLK  out        P3_11 BUSY     in
 *   P3_5  DIN   out        P3_12 /PENIRQ  in, low while the panel is pressed
 *
 * A conversion: /CS low, 8 command bits on DIN taken at rising DCLK edges,
 * one clock while it converts, then the 12-bit result on DOUT, MSB first,
 * changing at falling edges. The stock firmware reads X with 0xD0 and Y with
 * 0x90: 12 bits, differential, powered down between conversions, so /PENIRQ
 * works. The result is raw, X from the right edge, Y from the bottom; on
 * the radio about 450..3630 and 760..3370 from corner to corner.
 *
 * To pixels as the stock firmware (its 0x2008d4f8 and 0x2008d5b0): the
 * calibration holds the raw values at four crosses centred on pixels
 * (25, 25), (454, 25), (25, 246), (454, 246). It is in the EEPROM at 0x3FF30,
 * tagged "SX4075 V0.10-000" at 0x3FF40; without it, or with a value out of
 * range, the stock firmware's defaults. */
#include "board.h"
#include "eeprom.h"
#include "lib.h"
#include "pins.h"
#include "touch.h"

#define DCLK    (1u << 4)
#define DIN     (1u << 5)
#define DOUT    (1u << 6)
#define CS      (1u << 10)
#define BUSY    (1u << 11)
#define PENIRQ  (1u << 12)

#define TOUCH_X 0xD0
#define TOUCH_Y 0x90

/* raw values at the crosses, in the EEPROM's order */
enum { TL_X, TL_Y, TR_X, TR_Y, BL_X, BL_Y, BR_X, BR_Y, CAL_N };
static uint16_t cal[CAL_N] = {           /* the stock firmware's defaults */
    [TL_X] = 3705, [TL_Y] = 3351, [TR_X] = 418, [TR_Y] = 3337,
    [BL_X] = 3702, [BL_Y] = 655,  [BR_X] = 413, [BR_Y] = 651,
};

int touch_calibrate(void)
{
    static const char tag[16] = "SX4075 V0.10-000";
    uint8_t b[32];
    uint16_t v[CAL_N];

    if (eeprom_read(TOUCH_CAL_ADDR, b, sizeof b) || memcmp(b + 16, tag, sizeof tag))
        return 0;
    for (int i = 0; i < CAL_N; i++) {
        int left_or_top = i == TL_X || i == TL_Y || i == BL_X || i == TR_Y;

        v[i] = b[2 * i] | b[2 * i + 1] << 8;
        if (left_or_top ? v[i] < 2048 || v[i] > 4095 : v[i] >= 2048)
            return 0;                   /* as the stock firmware: all or none */
    }
    memcpy(cal, v, sizeof cal);
    return 1;
}

/* y on the line through (x0, y0), (x1, y1); between them only if @clamp */
static int interp(int v, int x0, int x1, int y0, int y1, int clamp)
{
    if (x1 == x0)
        return y0;
    if (clamp && v <= x0)
        return y0;
    if (clamp && v >= x1)
        return y1;
    return y0 + (v - x0) * (y1 - y0) / (x1 - x0);
}

static unsigned limit(int v, int max)
{
    return v < 0 ? 0 : v > max ? max : v;
}

void touch_pixel(unsigned x, unsigned y, unsigned *px, unsigned *py)
{
    /* the raw X of the left and right edges at this height, the raw Y of
     * the top and bottom edges at this place across */
    int left = interp(y, cal[BL_Y], cal[TL_Y], cal[BL_X], cal[TL_X], 1);
    int right = interp(y, cal[BR_Y], cal[TR_Y], cal[BR_X], cal[TR_X], 1);
    int top = interp(x, cal[TR_X], cal[TL_X], cal[TR_Y], cal[TL_Y], 1);
    int bottom = interp(x, cal[BR_X], cal[BL_X], cal[BR_Y], cal[BL_Y], 1);

    *px = 479 - limit(interp(x, right, left, 25, 454, 0), 479);
    *py = 271 - limit(interp(y, bottom, top, 25, 246, 0), 271);
}

/* half a DCLK period: the TSC2046 takes up to 2 MHz; slow, so that the
 * panel settles in the acquisition clocks */
static void half_clock(void)
{
    for (uint32_t t0 = ticks(); ticks() - t0 < 12;)  /* 2 us: the panel settles, the hold does not droop */
        ;
}

void touch_start(void)
{
    pins_gpio(3, DCLK | DIN | CS | DOUT | BUSY | PENIRQ);
    pins_output(3, CS, 1);
    pins_output(3, DCLK | DIN, 0);
    pins_input(3, DOUT | BUSY | PENIRQ);
}

static unsigned convert(uint8_t command)
{
    unsigned v = 0;

    P(3) &= ~CS;
    half_clock();
    for (int i = 7; i >= 0; i--) {
        P(3) = command >> i & 1 ? P(3) | DIN : P(3) & ~DIN;
        half_clock();
        P(3) |= DCLK;
        half_clock();
        P(3) &= ~DCLK;
    }
    P(3) &= ~DIN;
    for (int i = 0; i < 16; i++) {          /* the busy clock, 12 bits, 3 zeros */
        half_clock();
        P(3) |= DCLK;
        v = v << 1 | !!(PPR(3) & DOUT);
        half_clock();
        P(3) &= ~DCLK;
    }
    P(3) |= CS;
    return v >> 3 & 0xFFF;
}

/* /PENIRQ, given time to settle after a conversion */
static int pressed(void)
{
    for (uint32_t t0 = ticks(); ticks() - t0 < 60;)  /* 10 us */
        ;
    return !(PPR(3) & PENIRQ);
}

static void sort(unsigned *v, int n)
{
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (v[j] < v[i]) {
                unsigned t = v[i];

                v[i] = v[j], v[j] = t;
            }
}

static unsigned near(unsigned a, unsigned b)
{
    return a > b ? a - b < 60 : b - a < 60;
}

/* Eight readings of each; the middle four, if they agree, averaged. The
 * first steady result as a finger lands can still be off by a lot (seen on
 * the radio), so a position counts when it agrees with the one before. */
struct touch_debug touch_debug;

int touch_read(unsigned *x, unsigned *y)
{
    enum { N = 8, SPREAD = 100, SETTLE = 3 };
    static unsigned last_x, last_y;
    static int last;
    unsigned xs[N], ys[N], ax, ay;
    int had = last;

    last = 0;
    if (!pressed())
        return TOUCH_NONE;
    touch_debug.pressed++;
    /* each axis in a block, its first readings thrown away: switching the
     * driven layer, the panel takes time to charge, the more the farther
     * from its contacts. Taken in turn X, Y, X, Y, the readings came out
     * low or unsteady over the top right (the MHz digits never gave a
     * touch; raw Y 1979 where the edge is 3270) [HW, 2026-12-10]. */
    for (int i = 0; i < SETTLE; i++)
        convert(TOUCH_X);
    for (int i = 0; i < N; i++)
        xs[i] = convert(TOUCH_X);
    for (int i = 0; i < SETTLE; i++)
        convert(TOUCH_Y);
    for (int i = 0; i < N; i++)
        ys[i] = convert(TOUCH_Y);
    if (!pressed())
        return TOUCH_NONE;
    sort(xs, N);
    sort(ys, N);
    touch_debug.x_lo = xs[0], touch_debug.x_hi = xs[N - 1];
    touch_debug.y_lo = ys[0], touch_debug.y_hi = ys[N - 1];
    if (xs[N / 2 + 1] - xs[N / 2 - 2] > SPREAD || ys[N / 2 + 1] - ys[N / 2 - 2] > SPREAD) {
        touch_debug.spread++;
        return TOUCH_UNSTEADY;
    }
    ax = (xs[2] + xs[3] + xs[4] + xs[5]) / 4;
    ay = (ys[2] + ys[3] + ys[4] + ys[5]) / 4;
    last = 1;
    if (!had || !near(ax, last_x) || !near(ay, last_y)) {
        touch_debug.moved++;
        last_x = ax, last_y = ay;
        return TOUCH_UNSTEADY;
    }
    touch_debug.at++;
    *x = last_x = ax;
    *y = last_y = ay;
    return TOUCH_AT;
}
