/* The IC-705 LCD, brought up as the stock firmware does it. Traced in the
 * emulator (QEMU trace memory_region_ops_write) from a stock power-on, and
 * read in the stock main image:
 *
 *   0x20198e34  board "LCD open": R_VDC5_Initialize (0x2012821c), sync
 *               control (0x201283b4), TCON (0x2019950c), display output
 *               (0x20128484 -> 0x2012c060)
 *   0x20198d48  VDC50 module clock, bus request, then the pins (0x20199388)
 *   0x2019914c, 0x20199058  graphics plane GR2: read setup, start
 *   0x2013cf7c  "LCD close": pins back to GPIO, P6_7 low
 *
 * The panel is 480x272 RGB565, scanned 530 clocks x 287 lines, with no
 * command interface: the stock firmware sends it nothing over SPI. Its 20
 * signals are P6_8..15 (function 6), P10_8..15 and P11_12..15 (function 5).
 * P6_7 goes high with them and low when the LCD closes: LCD_ON, the panel's
 * DISP (service manual p80, J71 pin 6). P8_15 is LCD_PWS, the display
 * unit's supply switch (J71 pin 26): high while the stock firmware runs.
 *
 * The backlight belongs to the sub-CPU (TIM2 CH1 on its PA15, BKLV), set
 * through its register block over the link (sublink.c). After a switch-off
 * the sub-CPU has stopped that PWM: the stock firmware first sends the
 * power-on frames (sublink_start()).
 *
 * The automatic backlight is the stock firmware's too (main image
 * 0x20061bfc): the light sensor PHOTOL on AN0, its 10-bit reading through
 * 0 50 800 1023 -> 0 400 1150 3000, filtered (up fast, down slowly), then
 * 0..3000 -> 25..768, at most 415, on the PWM steps of its curve; a step
 * every 0.1 s. 25 and 768 are the defaults of a calibration pair the stock
 * firmware keeps in its settings. The stock firmware starts the filter from
 * its manual level; this program from the first reading. */
#include <stdint.h>
#include "adc.h"
#include "board.h"
#include "lcd.h"
#include "pins.h"
#include "sublink.h"

/* module stop and bus requests */
#define STBCR9      REG8(0xFCFE0438)        /* bit 1: VDC50 */
#define STBREQ2     REG8(0xFCFE0034)        /* bit 5: VDC50 bus stop request */
#define STBACK2     REG8(0xFCFE0044)

#define PWRS        (1u << 15)              /* P7_15: the radio's supply rails */
#define LCD_EN      (1u << 7)               /* P6_7: LCD_ON, to the panel's DISP */
#define LCD_PWS     (1u << 15)              /* P8_15: LCD_PWS, the display unit's supply */

#define VDC5(off)   REG32(0xFCFF7400 + (off) - 0x7400)  /* offsets as in the trace */
#define PANEL_CLK   REG16(0xFCFF7A98)

static unsigned backlight = ~0u;

void lcd_backlight(unsigned level)
{
    uint8_t v[2];

    if (level > 416)
        level = 416;
    v[0] = level >> 8;                      /* registers 0, 1: TIM2 CCR1 */
    v[1] = level;
    /* Not register 2 (outputs): radio.c alone writes it. Written here as
     * 0x04 it took BTHOP low, and the Bluetooth module switched itself off
     * ("00 00") 15 ms after a backlight change [HW, 2026-12-12]. */
    sublink_write(0, v, 2);
    backlight = level;
}

unsigned lcd_backlight_level(void)
{
    return backlight;
}

/* ---- automatic backlight, as the stock firmware ---- */

/* PHOTOL, 0..1023: more light, higher */
unsigned lcd_light(void)
{
    return adc_read(0);
}

/* y at @x on the line through the points (xs[i], ys[i]) */
static unsigned interpolate(unsigned x, const uint16_t *xs, const uint16_t *ys, int n)
{
    if (x <= xs[0])
        return ys[0];
    for (int i = 1; i < n; i++)
        if (x <= xs[i])
            return ys[i - 1] + (x - xs[i - 1]) * (ys[i] - ys[i - 1]) / (xs[i] - xs[i - 1]);
    return ys[n - 1];
}

/* The stock firmware's backlight curve has 256 steps: 1..128, then every
 * second value to 316, then every third to 415. A level goes up to the next
 * step. */
static unsigned curve_step(unsigned p)
{
    if (p <= 128)
        return p ? p : 1;
    if (p <= 316)
        return (p + 1) & ~1u;
    return 316 + (p - 316 + 2) / 3 * 3;
}

static unsigned ambient;                    /* 0..3000, filtered */

void lcd_auto_backlight(int first)
{
    static const uint16_t sensor[] = { 0, 50, 800, 1023 };
    static const uint16_t light[] = { 0, 400, 1150, 3000 };
    static const uint16_t span[] = { 0, 3000 }, pwm[] = { 25, 768 };
    unsigned now = interpolate(lcd_light(), sensor, light, 4), level;

    if (first) {
        ambient = now;
    } else if (now > ambient) {             /* brighter: k = 97/1024, rounded up */
        ambient = ((((now << 6) * 97 + (ambient << 6) * (1024 - 97)) >> 10) + 63) >> 6;
    } else {                                /* darker: k = 10/1024 */
        ambient = (((now << 6) * 10 + (ambient << 6) * (1024 - 10)) >> 10) >> 6;
    }
    level = interpolate(ambient, span, pwm, 2);
    level = curve_step(level > 415 ? 415 : level);
    if (level != backlight)
        lcd_backlight(level);
}

/* ---- VDC5 ---- */

void lcd_on(const void *fb)
{
    pins_output(7, PWRS, 1);                /* the radio's rails */
    pins_output(8, LCD_PWS, 1);             /* the display unit's own supply */
    delay_ms(50);

    STBCR9 &= ~0x02;                        /* VDC50 clock on */
    (void)STBCR9;
    STBREQ2 &= ~0x20;                       /* and its bus */
    for (uint32_t t0 = ticks(); STBACK2 & 0x20;)
        if (ticks() - t0 > 10 * TICKS_PER_MS)
            break;

    pins_function(6, 0xFF00, 6);
    pins_function(10, 0xFF00, 5);
    pins_function(11, 0xF000, 5);
    pins_output(6, LCD_EN, 1);

    /* system: panel clock (ICKSEL 3, divider 7), interrupts off */
    PANEL_CLK = 0;
    VDC5(0x7404) = 0;
    PANEL_CLK = 0x3007;
    PANEL_CLK = 0x3107;
    VDC5(0x7A8C) = 0;
    VDC5(0x7A90) = 0;
    VDC5(0x7A94) = 0;

    /* sync: 530 x 287 total, 480 x 272 active from (35, 12); SC0, SC1, OIR */
    static const uint32_t sc[2] = { 0x7500, 0x7C00 };
    for (int i = 0; i < 2; i++) {
        VDC5(sc[i] + 0x04) = 0;
        VDC5(sc[i] + 0x08) = 0xFFFF0000;
        VDC5(sc[i] + 0x0C) = i ? 0x101 : 0x1;
        VDC5(sc[i] + 0x10) = 0x011F0212;
        VDC5(sc[i] + 0x14) = 0;
        VDC5(sc[i] + 0x18) = 0x000C0110;
        VDC5(sc[i] + 0x1C) = 0x002301E0;
        VDC5(sc[i] + 0x00) = 0x110;
    }
    VDC5(0x7E84) = 0;
    VDC5(0x7E88) = 0;
    VDC5(0x7E8C) = 0;
    VDC5(0x7E90) = 0x212;
    VDC5(0x7E94) = 1;
    VDC5(0x7E98) = 0x000C0110;
    VDC5(0x7E9C) = 0x002301E0;
    VDC5(0x7E80) = 0x110;

    /* TCON: STVA (vertical sync), STH (horizontal sync), DE; output RGB565 */
    VDC5(0x7984) = 0x01090000;
    VDC5(0x7988) = 0x14;
    VDC5(0x798C) = 0x10;
    VDC5(0x7990) = 0x00180220;
    VDC5(0x7994) = 0x2;
    VDC5(0x7998) = 0x2;
    VDC5(0x799C) = 0x17;
    VDC5(0x79A0) = 0x002301E0;
    VDC5(0x79A4) = 0;
    VDC5(0x79C0) = 0;
    VDC5(0x7A24) = 0;
    VDC5(0x7A04) = 0x2000;
    VDC5(0x7A14) = 0x20000;

    /* every plane off but GR1's default, as the stock driver leaves them */
    VDC5(0x774C) = 0;
    VDC5(0x7700) = 0x10;
    VDC5(0x77CC) = 0;
    VDC5(0x7780) = 0x10;
    VDC5(0x77A0) = 1;
    VDC5(0x77D0) = 0;
    VDC5(0x7E4C) = 0;
    VDC5(0x7E00) = 0x110;
    VDC5(0x7FCC) = 0;
    VDC5(0x7F80) = 0x10;
    VDC5(0x7FA0) = 0;
    VDC5(0x7EEC) = 0;
    VDC5(0x7E80) = 0x110;
    VDC5(0x7620) = 0;
    VDC5(0x7600) = 0x10;
    VDC5(0x7D20) = 0x10000001;
    VDC5(0x7D00) = 0x110;
    VDC5(0x7E20) = 5;
    VDC5(0x7E34) = 0;
    VDC5(0x7E38) = 0x00FF0000;
    VDC5(0x7980) = 1;                       /* TCON update */
    VDC5(0x7A00) = 1;                       /* output update */

    /* GR2, the plane the stock UI uses: 480 x 272 RGB565 from @fb */
    VDC5(0x7708) = 0x100;
    VDC5(0x770C) = (uint32_t)fb;
    VDC5(0x7710) = 0x03C00000;              /* 960 bytes a line */
    VDC5(0x7718) = 0x010F07FF;              /* 272 lines */
    VDC5(0x771C) = 0x01DF1800;              /* 480 pixels, RGB565 */
    VDC5(0x7724) = 0x000C0110;
    VDC5(0x7728) = 0x002301E0;
    VDC5(0x772C) = 0x000C0110;
    VDC5(0x7730) = 0x002301E0;
    VDC5(0x7734) = 0;
    VDC5(0x7738) = 0x00FF0000;
    VDC5(0x7720) = 2;                       /* this plane only (stock: 3, blend) */
    VDC5(0x7704) = 1;                       /* read the frame buffer */

    /* start: sync generators, then every plane's update */
    VDC5(0x7580) = 0x100011;
    VDC5(0x7C80) = 0x100011;
    VDC5(0x7F00) = 0x11;
    VDC5(0x7600) = 0x11;
    VDC5(0x7D00) = 0x111;
    VDC5(0x7700) = 0x111;
    VDC5(0x7780) = 0x11;
    VDC5(0x7F80) = 0x11;

    sublink_start();
    delay_ms(200);                          /* about 11 frames, as the stock firmware */
    lcd_auto_backlight(1);
}

/* As the stock "LCD close": backlight off, plane off, pins back to GPIO,
 * panel enable low. PWRS stays as it is. */
void lcd_off(void)
{
    static const uint8_t off[3] = { 0, 0, 0 };  /* backlight 0, outputs off */
    static const uint8_t zfreq[5] = { 0, 0, 0, 0, 0 };  /* clear sub-CPU cached freq for next boot */

    sublink_write(6, zfreq, 5);
    sublink_write(0, off, 3);
    sublink_command(0xA3);                  /* as the stock firmware at power off */
    backlight = 0;
    VDC5(0x7704) = 0;
    VDC5(0x7720) = 0;
    VDC5(0x7700) = 0x111;
    delay_ms(20);
    pins_gpio(6, 0xFF00);
    pins_gpio(10, 0xFF00);
    pins_gpio(11, 0xF000);
    pins_output(6, LCD_EN, 0);
    pins_output(8, LCD_PWS, 0);
}
