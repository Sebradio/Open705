/* touch.c: the calibration from the EEPROM, raw positions to pixels */
#include <stdio.h>
#include "host.h"
#include "../drivers/touch.c"

static uint8_t eeprom_image[0x40000];

/* the eight values and the tag where the stock firmware keeps them */
static void put_cal(const uint16_t *v, const char *tag)
{
    for (int i = 0; i < CAL_N; i++) {
        eeprom_image[TOUCH_CAL_ADDR + 2 * i] = v[i];
        eeprom_image[TOUCH_CAL_ADDR + 2 * i + 1] = v[i] >> 8;
    }
    memcpy(eeprom_image + TOUCH_CAL_ADDR + 16, tag, 16);
}

/* each cross's raw position comes out at the cross, within a pixel */
static void check_crosses(void)
{
    static const struct { int x, y, px, py; } at[] = {
        { TL_X, TL_Y, 25, 25 }, { TR_X, TR_Y, 454, 25 },
        { BL_X, BL_Y, 25, 246 }, { BR_X, BR_Y, 454, 246 },
    };

    for (int i = 0; i < 4; i++) {
        unsigned px, py;

        touch_pixel(cal[at[i].x], cal[at[i].y], &px, &py);
        CHECK((int)px >= at[i].px - 1 && (int)px <= at[i].px + 1);
        CHECK((int)py >= at[i].py - 1 && (int)py <= at[i].py + 1);
        if (px < at[i].px - 1u || px > at[i].px + 1u || py < at[i].py - 1u || py > at[i].py + 1u)
            printf("  cross %d at %u, %u\n", i, px, py);
    }
}

static void test_defaults(void)
{
    unsigned px, py;

    check_crosses();
    /* docs/ic705/BOARD.md: raw 500..3500 is about X 443..52, Y 259..12 */
    touch_pixel(500, 500, &px, &py);
    CHECK(px >= 441 && px <= 445);
    CHECK(py >= 257 && py <= 261);
    touch_pixel(3500, 3500, &px, &py);
    CHECK(px >= 50 && px <= 54);
    CHECK(py >= 10 && py <= 14);
    /* past the edges: on the screen still */
    touch_pixel(0, 0, &px, &py);
    CHECK_EQ(px, 479);
    CHECK_EQ(py, 271);
    touch_pixel(4095, 4095, &px, &py);
    CHECK_EQ(px, 0);
    CHECK_EQ(py, 0);
}

static void test_from_eeprom(void)
{
    static const uint16_t other[CAL_N] = { 3600, 3300, 450, 3250, 3650, 700, 400, 720 };
    uint16_t bad[CAL_N];
    uint16_t before[CAL_N];

    host_eeprom(eeprom_image);
    CHECK_EQ(touch_calibrate(), 0);                     /* blank: no tag */

    put_cal(other, "SX4075 V0.10-000");
    CHECK_EQ(touch_calibrate(), 1);
    CHECK_EQ(cal[TL_X], 3600);
    CHECK_EQ(cal[BR_Y], 720);
    check_crosses();

    memcpy(before, cal, sizeof cal);
    for (int i = 0; i < CAL_N; i++) {                   /* each out of range: none taken */
        memcpy(bad, other, sizeof bad);
        bad[i] = i == TL_X || i == TL_Y || i == BL_X || i == TR_Y ? 1000 : 3000;
        put_cal(bad, "SX4075 V0.10-000");
        CHECK_EQ(touch_calibrate(), 0);
        CHECK_EQ(memcmp(cal, before, sizeof cal), 0);
    }
    put_cal(other, "SX4075 V0.11-000");                 /* another tag */
    CHECK_EQ(touch_calibrate(), 0);
    host_eeprom(0);                                     /* no answer */
    CHECK_EQ(touch_calibrate(), 0);
}

int main(void)
{
    test_defaults();
    test_from_eeprom();
    return check_done("test_touch");
}
