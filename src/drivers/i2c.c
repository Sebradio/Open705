/* I2C by hand on port 1 pins (i2c.h) */
#include "board.h"
#include "i2c.h"
#include "pins.h"

/* about 100 kHz */
static void half_bit(void)
{
    for (uint32_t t0 = ticks(); ticks() - t0 < 30;)  /* 5 us */
        ;
}

/* PM(1) is read, changed, written: with interrupts off, so the other bus
 * in another task does not undo this one's change */
static void let_go(uint16_t pin)
{
    uint32_t c = pins_irq_off();

    PM(1) |= pin;
    pins_irq_restore(c);
}

static void pull_low(uint16_t pin)
{
    uint32_t c = pins_irq_off();

    PM(1) &= ~pin;
    pins_irq_restore(c);
}

static int level(uint16_t pin)
{
    return !!(PPR(1) & pin);
}

static void start(const struct i2c_bus *b)     /* also a repeated start */
{
    let_go(b->sda);
    half_bit();
    let_go(b->scl);
    half_bit();
    pull_low(b->sda);
    half_bit();
    pull_low(b->scl);
    half_bit();
}

static void stop(const struct i2c_bus *b)
{
    pull_low(b->sda);
    half_bit();
    let_go(b->scl);
    half_bit();
    let_go(b->sda);
    half_bit();
}

static int clock_bit(const struct i2c_bus *b, int bit)   /* the level SDA had on the high clock */
{
    int got;

    if (bit)
        let_go(b->sda);
    else
        pull_low(b->sda);
    half_bit();
    let_go(b->scl);
    for (uint32_t t0 = ticks(); !level(b->scl) && ticks() - t0 < TICKS_PER_MS;)
        ;                               /* a chip may hold the clock low */
    half_bit();
    got = level(b->sda);
    pull_low(b->scl);
    return got;
}

static int send_byte(const struct i2c_bus *b, uint8_t v)     /* 1 if acknowledged */
{
    for (int i = 7; i >= 0; i--)
        clock_bit(b, v >> i & 1);
    return !clock_bit(b, 1);
}

static uint8_t receive_byte(const struct i2c_bus *b, int ack)
{
    uint8_t v = 0;

    for (int i = 0; i < 8; i++)
        v = v << 1 | clock_bit(b, 1);
    clock_bit(b, !ack);
    return v;
}

static void bus_init(struct i2c_bus *b)
{
    uint32_t c;

    if (b->ready)
        return;
    pins_gpio(1, b->scl | b->sda);
    PSR(1) = (uint32_t)(b->scl | b->sda) << 16;    /* latch low: driven, they only go low */
    c = pins_irq_off();
    PIBC(1) |= b->scl | b->sda;
    pins_irq_restore(c);
    let_go(b->scl);
    let_go(b->sda);
    for (int i = 0; i < 9; i++)         /* a chip left mid-byte lets SDA go */
        clock_bit(b, 1);
    stop(b);
    b->ready = 1;
}

int i2c_write(struct i2c_bus *b, uint8_t dev, const uint8_t *wr, int nw)
{
    int ok;

    bus_init(b);
    start(b);
    ok = send_byte(b, dev << 1);
    for (int i = 0; ok && i < nw; i++)
        ok = send_byte(b, wr[i]);
    stop(b);
    return ok ? 0 : -1;
}

int i2c_read(struct i2c_bus *b, uint8_t dev, const uint8_t *wr, int nw, uint8_t *buf, int n)
{
    int ok;

    bus_init(b);
    start(b);
    ok = send_byte(b, dev << 1);
    for (int i = 0; ok && i < nw; i++)
        ok = send_byte(b, wr[i]);
    if (ok) {
        start(b);
        ok = send_byte(b, dev << 1 | 1);
    }
    for (int i = 0; ok && i < n; i++)
        buf[i] = receive_byte(b, i < n - 1);
    stop(b);
    return ok ? 0 : -1;
}
