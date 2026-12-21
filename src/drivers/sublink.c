/* The link to the sub-CPU (STM32L051, IC901), which runs Icom's own program:
 * the backlight, the RX/TX LEDs, the front-panel keys and a few readings.
 *
 * Wiring (docs/ic705/IO_MAP.md):
 *   SCIF3 SCK, TxD, RxD (P5_2..4)  <->  its SPI1, SCIF3 the clock master
 *   P7_11 SCTRG  ->  low: a frame for it (wakes it from STOP)
 *   P7_9  SCACK  <-  low: it is ready for the frame
 *   P5_3  SCTXD  ->  between frames a GPIO; low: "send me what you have"
 *   P5_4  SCRXD  <-  between frames low: "I have something for you"
 *
 * Both ways the frames are "fc <first> <values...> fe": values for its
 * register block from @first on, or from its block to ours. A value of
 * 0xF0 or more goes as "ff <low nibble>". Commands to it are "fb <c> <c> fe".
 *
 * Its block as it reports it (sublink_regs()), found on the radio:
 *   0x00..0x02   unknown ("71 4d 70" on one radio)
 *   0x03..0x0E   its program's version, ASCII ("120E00101E00")
 *   0x20..       readings, two bytes each, 7 bits in each byte: the key
 *                ladders (1023 with no key), then others not yet known
 *   0x33, 0x34   the front-panel keys, one bit each (keys.c)
 * It sends the whole block once after start-up, then what changes.
 *
 * Its block as it takes it from us (sublink_write(); the handler at
 * 0x08003a80 in its program):
 *   0, 1    backlight: TIM2 CCR1, big-endian, out of 416
 *   2       outputs: bit 0 RX LED (PA11), 1 TX LED (PA12), 2 TEMP_PWS (PB2,
 *           the thermistor's supply), 3 BT_TEST (PH0), 4 BTHOP (PH1, the
 *           Bluetooth module's power). The stock firmware keeps it at 0x04
 *   3..10   frequency in BCD (6..10) and the duplex shift (3..5); it picks
 *           the band from it
 *   11..13  requests for data back (readings, status), one bit each
 *   14..21  the thresholds of the front-panel key ladders: four pairs, ADC
 *           value (8 bits) from..to for keys 4, 3, 2, 1
 *
 * Not safe from two tasks at once: one task owns the link. */
#define LOG_TAG "sub"
#include "board.h"
#include "lib.h"
#include "log.h"
#include "pins.h"
#include "sublink.h"

#define STBCR4      REG8(0xFCFE0424)        /* bit 4: SCIF3 */

#define SCTRG       (1u << 11)              /* P7_11 */
#define SCACK       (1u << 9)               /* P7_9 */
#define SCSCK       (1u << 2)               /* P5_2..4 */
#define SCTXD       (1u << 3)
#define SCRXD       (1u << 4)

/* SCIF3, clock-synchronous master of the sub-CPU's SPI1 */
#define SCIF3       0xE8008800
#define SCSMR       REG16(SCIF3 + 0x00)
#define SCBRR       REG8(SCIF3 + 0x04)
#define SCSCR       REG16(SCIF3 + 0x08)
#define SCFTDR      REG8(SCIF3 + 0x0C)
#define SCFSR       REG16(SCIF3 + 0x10)
#define SCFRDR      REG8(SCIF3 + 0x14)
#define SCFCR       REG16(SCIF3 + 0x18)
#define SCFDR       REG16(SCIF3 + 0x1C)     /* 12:8 bytes to send, 4:0 received */
#define SCSPTR      REG16(SCIF3 + 0x20)
#define SCFSR_TEND  (1u << 6)
#define SCFSR_TDFE  (1u << 5)
#define SCSCR_TE    0x20
#define SCSCR_RE    0x10

static int ready;
static struct sublink_stats stats;

/* the last frames sent, for sublink_recent(): when, and their first bytes */
#define NRECENT 8
static struct { uint32_t t; uint8_t b[6]; uint8_t n; } recent[NRECENT];
static unsigned recent_i;
static uint8_t regs[SUBLINK_REGS];

static void link_init(void)
{
    if (ready)
        return;
    STBCR4 &= ~0x10;                        /* SCIF3 clock on */
    (void)STBCR4;
    SCSCR = 0;
    SCSPTR = 3;
    SCFCR = 6;                              /* both FIFOs reset */
    SCFSR = 0;
    SCSMR = 0x80;                           /* clock synchronous */
    SCBRR = 7;
    SCFCR = 0x30;
    pins_function(5, SCSCK | SCRXD, 5);     /* SCK and RxD stay SCIF3 */
    pins_output(5, SCTXD, 1);               /* TxD a GPIO between frames, high */
    PIBC(7) |= SCACK;
    pins_output(7, SCTRG, 1);
    delay_ms(10);                           /* it sees the lines idle first */
    ready = 1;
}

const struct sublink_stats *sublink_stats(void)
{
    return &stats;
}

/* Several tasks use the link: the gui task (the backlight), the dsp task
 * (radio.c), the Bluetooth task (register 2, through radio_sub2_send())
 * and the input task (sublink_poll). A frame out and a frame in each own
 * SCIF3 and P5_x/P7_11 from start to end, so one at a time: APP.BIN's
 * sublink_lock() is a recursive FreeRTOS mutex (rtos/hooks.c); BOOT.BIN,
 * one task, has these that do nothing. */
__attribute__((weak)) void sublink_lock(void) {}
__attribute__((weak)) void sublink_unlock(void) {}

static int wait_scack(int level)
{
    for (uint32_t t0 = ticks(); !!(PPR(7) & SCACK) != level;)
        if (ticks() - t0 > 50 * TICKS_PER_MS)
            return 0;
    return 1;
}

/* One frame to it, as the stock firmware sends one: request, wait for the
 * acknowledge, clock the bytes out, release.
 *
 * TEND reads 1 from reset and stays 1 until software writes 0 to it, so it
 * is cleared before the bytes go in; done is then the FIFO empty and TEND
 * set again by the last bit. Without that the wait ends at once and TE goes
 * off before anything is sent. */
static void send_frame(const uint8_t *b, int n)
{
    int ok = 1;

    sublink_lock();
    link_init();
    stats.sent++;
    {
        unsigned k = recent_i++ % NRECENT;

        recent[k].t = ticks();
        recent[k].n = (uint8_t)(n < 6 ? n : 6);
        memcpy(recent[k].b, b, recent[k].n);
    }
    PSR(7) = SCTRG << 16;                   /* SCTRG low (one bit: the DSP's
                                               pins are on port 7 too) */
    ok &= wait_scack(0);
    pins_function(5, SCTXD, 5);
    SCFSR = SCFSR & ~(SCFSR_TEND | SCFSR_TDFE);
    {
        uint32_t t0 = ticks();
        int i = 0;

        for (; i < n && i < 16; i++)        /* the FIFO holds 16 */
            SCFTDR = b[i];
        SCSCR = SCSCR_TE;
        while (i < n && ticks() - t0 < 10 * TICKS_PER_MS)
            if ((SCFDR >> 8 & 0x1F) < 16)
                SCFTDR = b[i++];
        while ((SCFDR >> 8 & 0x1F) && ticks() - t0 < 10 * TICKS_PER_MS)
            ;
        while (!(SCFSR & SCFSR_TEND) && ticks() - t0 < 10 * TICKS_PER_MS)
            ;
        ok &= ticks() - t0 < 10 * TICKS_PER_MS;
    }
    delay_ms(1);                            /* the last byte's bits, with room */
    SCSCR = 0;
    pins_output(5, SCTXD, 1);
    pins_gpio(5, SCTXD);
    PSR(7) = SCTRG << 16 | SCTRG;           /* SCTRG high */
    ok &= wait_scack(1);
    stats.acked += ok;
    delay_ms(2);                            /* it handles the frame and re-arms */
    sublink_unlock();
}

/* the frames sent lately, oldest first, with how long ago (diagnostics:
 * does the BT module's shutdown follow one of them?) */
void sublink_recent(void)
{
    for (unsigned i = 0; i < NRECENT; i++) {
        unsigned k = (recent_i + i) % NRECENT;
        char hex[3 * 6 + 1];
        int m = 0;

        if (!recent[k].n)
            continue;
        for (int j = 0; j < recent[k].n; j++)
            m += format(hex + m, (int)sizeof hex - m, " %02x", recent[k].b[j]);
        hex[m] = 0;
        LOGW("  sub-CPU frame %lu ms ago:%s", (unsigned long)((ticks() - recent[k].t) / TICKS_PER_MS), hex);
    }
}

void sublink_write(unsigned first, const uint8_t *v, int n)
{
    uint8_t f[2 + 2 * 22 + 1];
    int len = 0;

    if (n > 22)
        n = 22;
    f[len++] = 0xFC;
    f[len++] = first;
    for (int i = 0; i < n; i++) {
        if (v[i] >= 0xF0) {                 /* not to be taken for fb..fe */
            f[len++] = 0xFF;
            f[len++] = v[i] & 0x0F;
        } else {
            f[len++] = v[i];
        }
    }
    f[len++] = 0xFE;
    send_frame(f, len);
}

void sublink_command(uint8_t c)
{
    const uint8_t f[] = { 0xFB, c, c, 0xFE };

    send_frame(f, sizeof f);
}

#define PMSR(n)     REG32(0xFCFE3800 + 4 * (n))
#define SCRES       (1u << 7)               /* P10_7: sub-CPU hardware reset (low = reset) */

/* Hardware-reset the STM32 sub-CPU via SCRES (P10_7), exact stock sequence
 * [FW 0x2007886C, SUBCPU_UPDATE.md 1.4]. Without this pulse, a warm restart
 * or short power-off leaves the STM32 in state 0 where sublink_start()'s
 * 0xA4/0xA3/0xA1 transitions can wipe R13 bit 0 (radio init), leaving RESPL
 * low, LMX2571 off (deaf RX) and TXS/VTXS/UTXS inhibited (0 W TX). */
static void sublink_hw_reset(void)
{
    pins_gpio(10, SCRES);
    PSR(10) = (uint32_t)SCRES << 16;        /* P10_7 output latch = 0 */
    PMSR(10) = (uint32_t)SCRES << 16;       /* P10_7 output: SCRES low */
    delay_ms(10);
    PMSR(10) = (uint32_t)SCRES << 16 | SCRES; /* P10_7 back to input: SCRES released */
    delay_ms(30);                           /* STM32 loader + app into clean sleep (state 1) */
}

/* What the stock firmware sends at power-on, in its order, before the first
 * backlight level. */
void sublink_start(void)
{
    /* registers 0..21: backlight and outputs off, no frequency, requests for
     * every reading, the key-ladder thresholds */
    static const uint8_t block[22] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0x0C, 0x3F, 0x03,
        0xE6, 0xCC, 0xB9, 0x8D, 0x74, 0x48, 0x35, 0x19,
    };
    static const uint8_t temp_pws = 0x04, readings = 0x3F;

    sublink_lock();
    link_init();
    sublink_hw_reset();
    sublink_command(0xA4);
    delay_ms(15);
    sublink_write(2, &temp_pws, 1);
    sublink_write(12, &readings, 1);
    sublink_command(0xA3);                  /* clean reset part into STOP (state 1) */
    delay_ms(15);
    sublink_command(0xA1);                  /* wake into run (state 0) + full init */
    delay_ms(15);
    sublink_write(2, &temp_pws, 1);
    sublink_write(0, block, sizeof block);  /* R13 bit 0 = radio init (RESPL + LMX2571 + FP_*) */
    delay_ms(10);
    sublink_unlock();
}

/* "fc <first> <values> fe" into regs[] */
static int take_frame(const uint8_t *b, int n)
{
    int i = 0, at;

    while (i < n && b[i] != 0xFC)           /* anything before it */
        i++;
    if (n - i < 3 || b[n - 1] != 0xFE)
        return 0;
    at = b[i + 1];
    if (at == 0 && n - i > 2 + 0x0F) {      /* from 0 past its version: */
        stats.blocks++;                     /* it (re)started [open: the */
        if (stats.blocks > 1)               /* BT module's 00 00] */
            LOGW("the sub-CPU sent its whole block again (%u): restarted?", stats.blocks);
    }
    for (i += 2; i < n - 1; i++, at++) {
        uint8_t v = b[i];

        if (v == 0xFF && i + 1 < n - 1)
            v = 0xF0 | b[++i];
        if (at < SUBLINK_REGS)
            regs[at] = v;
    }
    return 1;
}

/* Fetch what it has: SCTXD low asks for it; it answers by letting SCRXD go
 * high (its SPI armed), and 1 ms later SCIF3 clocks the frame in, receive
 * only, up to the end byte 0xFE. Measured on the radio: SCRXD goes high
 * within microseconds; clocking at once loses the first bits, after 1 ms
 * every frame came whole. SCACK takes no part.
 *
 * It may not have the frame ready yet: the line then stays idle and reads
 * 0xFF (seen on the radio with its block after start-up). As the stock
 * firmware (0x20120cac), 0xFF before the start byte is skipped, and after
 * 10 of them it is let go; it asks again by pulling SCRXD low. */
int sublink_poll(void)
{
    uint8_t b[2 + 2 * SUBLINK_REGS + 1];
    uint32_t t0;
    int n = 0, idle = 0;

    if (!ready || (PPR(5) & SCRXD))
        return 0;
    sublink_lock();
    SCFCR = 0x32;                           /* receive FIFO reset */
    SCFCR = 0x30;
    SCFSR = 0;
    pins_output(5, SCTXD, 0);               /* "send it" */
    for (t0 = ticks(); !(PPR(5) & SCRXD) && ticks() - t0 < 5 * TICKS_PER_MS;)
        ;
    delay_ms(1);
    SCSCR = SCSCR_RE;                       /* SCIF3 clocks by itself */
    for (t0 = ticks(); n < (int)sizeof b && ticks() - t0 < 10 * TICKS_PER_MS;) {
        if (SCFDR & 0x1F) {
            b[n] = SCFRDR;
            if (b[0] == 0xFF) {             /* idle, not yet a frame */
                if (++idle >= 10)
                    break;
                continue;
            }
            if (b[n++] == 0xFE)
                break;
        }
    }
    SCSCR = 0;
    pins_output(5, SCTXD, 1);
    SCFSR = 0;
    sublink_unlock();
    if (!n) {                               /* nothing yet: it asks again */
        stats.idle++;
        return 0;
    }
    stats.received++;
    if (take_frame(b, n))
        return 1;
    stats.bad++;
    {
        char hex[3 * 24 + 1] = "";

        for (int i = 0; i < n && i < 24; i++)
            format(hex + 3 * i, 4, " %02x", b[i]);
        LOGW("a frame not understood, %d bytes:%s", n, hex);
    }
    return 0;
}

const uint8_t *sublink_regs(void)
{
    return regs;
}
