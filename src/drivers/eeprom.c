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
#include "pins.h"

#define SCL     (1u << 0)               /* P1_0 */
#define SDA     (1u << 1)               /* P1_1 */
#define CHIP    0x50                    /* 7-bit device address */
#define STRIPE  64

static int ready;

/* about 100 kHz */
static void half_bit(void)
{
    for (uint32_t t0 = ticks(); ticks() - t0 < 30;)  /* 5 us */
        ;
}

static void let_go(uint16_t pin)
{
    PM(1) |= pin;
}

static void pull_low(uint16_t pin)
{
    PM(1) &= ~pin;
}

static int level(uint16_t pin)
{
    return !!(PPR(1) & pin);
}

static void start(void)                 /* also a repeated start */
{
    let_go(SDA);
    half_bit();
    let_go(SCL);
    half_bit();
    pull_low(SDA);
    half_bit();
    pull_low(SCL);
    half_bit();
}

static void stop(void)
{
    pull_low(SDA);
    half_bit();
    let_go(SCL);
    half_bit();
    let_go(SDA);
    half_bit();
}

static int clock_bit(int bit)           /* the level SDA had on the high clock */
{
    int got;

    if (bit)
        let_go(SDA);
    else
        pull_low(SDA);
    half_bit();
    let_go(SCL);
    for (uint32_t t0 = ticks(); !level(SCL) && ticks() - t0 < TICKS_PER_MS;)
        ;                               /* a chip may hold the clock low */
    half_bit();
    got = level(SDA);
    pull_low(SCL);
    return got;
}

static int send_byte(uint8_t b)         /* 1 if acknowledged */
{
    for (int i = 7; i >= 0; i--)
        clock_bit(b >> i & 1);
    return !clock_bit(1);
}

static uint8_t receive_byte(int ack)
{
    uint8_t b = 0;

    for (int i = 0; i < 8; i++)
        b = b << 1 | clock_bit(1);
    clock_bit(!ack);
    return b;
}

static void bus_init(void)
{
    if (ready)
        return;
    pins_gpio(1, SCL | SDA);
    P(1) &= ~(SCL | SDA);               /* driven, they only go low */
    PIBC(1) |= SCL | SDA;
    let_go(SCL);
    let_go(SDA);
    for (int i = 0; i < 9; i++)         /* a chip left mid-byte lets SDA go */
        clock_bit(1);
    stop();
    ready = 1;
}

/* @n bytes from chip @chip, its address @at, within one stripe */
static int read_chip(int chip, uint32_t at, uint8_t *buf, int n)
{
    uint8_t dev = CHIP | chip << 1 | (at >> 16 & 1);
    int ok;

    start();
    ok = send_byte(dev << 1);
    ok = ok && send_byte(at >> 8);
    ok = ok && send_byte(at);
    if (ok) {
        start();
        ok = send_byte(dev << 1 | 1);
    }
    for (int i = 0; ok && i < n; i++)
        buf[i] = receive_byte(i < n - 1);
    stop();
    return ok ? 0 : -1;
}

int eeprom_read(uint32_t addr, uint8_t *buf, int n)
{
    bus_init();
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
