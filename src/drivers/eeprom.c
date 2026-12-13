/* The settings EEPROM, read only, as the stock firmware reads it.
 *
 * Two 1 Mbit I2C EEPROMs (IC705 and IC706, GT24C1024 class) on the RIIC0
 * pins, P1_0 SCL and P1_1 SDA. Each answers at two device addresses whose
 * low bit is its address bit 16: IC705 at 0x50/0x51, IC706 at 0x52/0x53.
 * A read is <device W> <address 15:8> <address 7:0>, a repeated start,
 * <device R>, then the data.
 *
 * The stock firmware sees them as one 256 KB space of 64-byte stripes,
 * IC705 and IC706 in turn (its 0x2005c41c; docs/ic705/BOARD.md): address
 * bit 6 picks the chip, the bits above it move down one. Its writes go
 * through the RIIC0 peripheral; its reads, as here, drive the two pins as
 * GPIO, open drain: a pin is let go (input, the pull-up takes it high) or
 * pulled low.
 *
 * Read only: nothing here sends a write. */
#include "board.h"
#include "eeprom.h"
#include "i2c.h"

#define CHIP    0x50                    /* 7-bit device address */
#define STRIPE  64

static struct i2c_bus bus = { 1u << 0, 1u << 1, 0 };     /* P1_0 SCL, P1_1 SDA */

/* @n bytes from chip @chip, its address @at, within one stripe */
static int read_chip(int chip, uint32_t at, uint8_t *buf, int n)
{
    uint8_t a[2] = { (uint8_t)(at >> 8), (uint8_t)at };

    return i2c_read(&bus, CHIP | chip << 1 | (at >> 16 & 1), a, 2, buf, n);
}

int eeprom_read(uint32_t addr, uint8_t *buf, int n)
{
    while (n > 0) {
        int chip = addr >> 6 & 1;
        uint32_t at = (addr >> 7) << 6 | (addr & (STRIPE - 1));
        int part = STRIPE - (int)(addr & (STRIPE - 1));

        if (part > n)
            part = n;
        if (addr + part > EEPROM_SIZE || read_chip(chip, at, buf, part))
            return -1;
        addr += part, buf += part, n -= part;
    }
    return 0;
}
