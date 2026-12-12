/* sublink.c: frames from the sub-CPU into its register block */
#include "host.h"
#include "../drivers/sublink.c"

static int take(const uint8_t *b, int n)
{
    return take_frame(b, n);
}
#define TAKE(...) take((const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }))

int main(void)
{
    CHECK_EQ(TAKE(0xFC, 0x00, 0x71, 0x4D, 0x70, 0xFE), 1);
    CHECK_EQ(regs[0], 0x71);
    CHECK_EQ(regs[2], 0x70);

    /* a value of 0xF0 or more as "ff <low nibble>" */
    CHECK_EQ(TAKE(0xFC, 0x33, 0xFF, 0x05, 0x08, 0xFE), 1);
    CHECK_EQ(regs[0x33], 0xF5);
    CHECK_EQ(regs[0x34], 0x08);

    /* idle bytes before the start: skipped */
    CHECK_EQ(TAKE(0xFF, 0xFF, 0xFC, 0x34, 0x01, 0xFE), 1);
    CHECK_EQ(regs[0x34], 0x01);

    /* not a frame: nothing changes */
    CHECK_EQ(TAKE(0xFC, 0x34, 0x02, 0x03), 0);          /* no end byte */
    CHECK_EQ(TAKE(0xFC, 0xFE), 0);                      /* too short */
    CHECK_EQ(TAKE(0xFF, 0xFF, 0xFF), 0);                /* only idle */
    CHECK_EQ(regs[0x34], 0x01);

    /* no values; values past the block are dropped */
    CHECK_EQ(TAKE(0xFC, 0x10, 0xFE), 1);
    CHECK_EQ(TAKE(0xFC, SUBLINK_REGS - 1, 0x11, 0x22, 0xFE), 1);
    CHECK_EQ(regs[SUBLINK_REGS - 1], 0x11);

    /* "ff" as the last value has no nibble after it: taken as 0xFF */
    CHECK_EQ(TAKE(0xFC, 0x20, 0xFF, 0xFE), 1);
    CHECK_EQ(regs[0x20], 0xFF);
    CHECK(sublink_regs() == regs);
    return check_done("test_sublink");
}
