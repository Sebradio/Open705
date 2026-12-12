/* Experiment (branch arm-dv-link): can the ARM send to the SHARC on its
 * own serial audio line, beside RSPI3's command words?
 *
 * The line: SSIF0's transmit data, P2_11 (function 4), the net DCR_PLAY,
 * to the SHARC's DAI P09 [SM p81]; the SHARC's SRU (stock's routing)
 * takes P09 into SPORT5B. Its clocks are those of every SSIF here: P2_8
 * BCLK and P2_9 FRM from the FPGA, so SSIF0 is a slave, as SSIF3
 * (scope_rx.c, which has already switched the SSIF modules on and set
 * up the clock pins).
 *
 * The pattern: a ring of RING words, word i = A5 in bits 31..24 and i in
 * bits 20..8 (24-bit data: bits 31..8 of each 32-bit word go out). DMA
 * channel 9 (scope_rx.c has 8) sends it into SSIF0's transmit register,
 * from two register sets, a half each, alternating (as scope_rx.c's
 * receive): the DMAC clears REN at each switch, play_poll() sets it again.
 * The SHARC counts what comes (src/dsp/main.c play_poll, status words
 * DB00005k).
 *
 * [HW, 2026-12-12] It works: the SHARC gets about 96k words a second, all
 * with the marker, the count unbroken; the round trip back through SSIF3
 * ("scope play lag") 4.78 ms, steady, of which 4.67 ms is the SHARC's
 * output ring. DSP.md, "Links between the ARM and the SHARC".
 *
 * Sound (play_audio_start(), play_audio_put()): the same ring and DMA, the
 * ring zeroed; each 48 kHz sample goes in both slots, bits 31..16 the
 * sample, bits 15..8 1 (the SHARC's main.c play_poll() knows it by them).
 * The writer keeps about AHEAD words in front of the DMA; play_poll()
 * zeroes what the DMA has sent, so that when the sound stops the ring
 * goes silent instead of playing its last 85 ms again and again. */
#include "board.h"
#include "lib.h"
#include "pins.h"
#include "regs.h"
#include "play_tx.h"
#include "scope_rx.h"

/* SSIF0 */
#define SSIF0       0xE820B000u
#define SSICR       REG32(SSIF0 + 0x00)
#define SSISR       REG32(SSIF0 + 0x04)
#define SSIFCR      REG32(SSIF0 + 0x10)
#define SSIFSR      REG32(SSIF0 + 0x14)
#define SSIFTDR     (SSIF0 + 0x18)
#define SSICR_TEN   (1u << 1)
#define SSIFCR_TIE  (1u << 3)           /* transmit requests (to the DMA) */
#define SSIFCR_RST  0x03u               /* both FIFOs reset */
/* slave, 32-bit system word, 24-bit data, I2S: as SSIF3 [FW 0x200FEDA8] */
#define SSICR_I2S   0x002B0030u

/* DMA channel 9 (channels 8..15 from 0xE8200400, 0x40 each) */
#define DMA9        0xE8200440u
#define N0SA        REG32(DMA9 + 0x00)
#define N0DA        REG32(DMA9 + 0x04)
#define N0TB        REG32(DMA9 + 0x08)
#define N1SA        REG32(DMA9 + 0x0C)
#define N1DA        REG32(DMA9 + 0x10)
#define N1TB        REG32(DMA9 + 0x14)
#define CRSA        REG32(DMA9 + 0x18)
#define CHSTAT      REG32(DMA9 + 0x24)
#define CHCTRL      REG32(DMA9 + 0x28)
#define CHCFG       REG32(DMA9 + 0x2C)
#define CHITVL      REG32(DMA9 + 0x30)
#define CHEXT       REG32(DMA9 + 0x34)
#define DMARS4      REG32(0xFCFE1010)   /* channel 8 in the low half, 9 in the high */
#define CHCTRL_SETEN  (1u << 0)
#define CHCTRL_CLREN  (1u << 1)
#define CHCTRL_SWRST  (1u << 3)
#define CHCTRL_CLREND (1u << 5)
#define CHCTRL_CLRTC  (1u << 6)
#define CHSTAT_EN   (1u << 0)
#define CHCFG_REN   (1u << 30)
#define CHCFG_DEM   (1u << 24)
/* scope_rx.c's receive set-up turned round: REN, RSW, DEM, the
 * destination fixed (DAD) and the source counting up, REQD (the request
 * is the destination's), 32-bit both sides, LVL, HIEN, SEL 1 (channel 9) */
#define CHCFG_TX    0x61222269u
#define DMARS_SSIF0_TX 0xE1u            /* MID 0x38 (SSIF0), RID 1 (transmit) */

#define RING        16384               /* two halves of 8192 words, 85 ms each */
static uint32_t ring[RING] __attribute__((aligned(32)));

/* the sound's place in the ring: the writer this far ahead of the DMA
 * (20 ms: the frames' jitter and the decoder's time), at least MIN (5 ms)
 * and at most MAX (100 ms: a DMR burst brings 60 ms at once); else it
 * starts again AHEAD in front. It was 40 ms ahead, and the DSP passed a
 * frame on only when its own playback reached it: the delay was longer
 * than OpenDMR's [the user]. */
#define AHEAD       1920
#define AHEAD_MIN   480
#define AHEAD_MAX   9600

struct play_stats play_stats;
static int audio;                       /* the ring holds sound */
static uint32_t wr;                     /* the next word the writer fills */
static uint32_t zeroed;                 /* play_poll() has zeroed up to here */

/* ring words [i, i + n) written back to memory, where the DMA reads them
 * (DCCMVAC); i + n may pass the end: the rest from the start */
static void clean(uint32_t i, uint32_t n)
{
    while (n) {
        uint32_t m = i + n > RING ? RING - i : n;

        for (uintptr_t a = (uintptr_t)&ring[i] & ~31u; a < (uintptr_t)&ring[i + m]; a += 32)
            __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a));
        n -= m;
        i = 0;
    }
    __asm__ volatile("dsb" ::: "memory");
}

/* where the DMA reads next, as a ring index; -1 if not in the ring */
static int dma_index(void)
{
    uint32_t a = CRSA;

    if (a < (uint32_t)ring || a >= (uint32_t)(ring + RING))
        return -1;
    return (int)((a - (uint32_t)ring) / 4);
}

static void start(void);

void play_start(void)
{
    for (int i = 0; i < RING; i++)
        ring[i] = 0xA5000000u | (uint32_t)i << 8;
    audio = 0;
    start();
}

void play_audio_start(void)
{
    if (play_stats.on && audio)
        return;
    memset(ring, 0, sizeof ring);
    audio = 1;
    start();
    wr = AHEAD;
    zeroed = 0;
}

/* A gap longer than this between two puts: a new over (DMR's bursts come
 * every 60 ms), placed AHEAD in front again. Left where the last one
 * ended, the writer could be anywhere up to AHEAD_MAX ahead: up to 80 ms
 * more delay, different every time. */
#define NEW_OVER_MS 150

/* n samples, each in a word tagged @tag (bits 15..8) followed by step - 1
 * frames of zeros: sound (tag 1, step 1), or a transmitter's frequency at
 * 48000 / step (tag 2, src/dsp/armlink.h) */
static int put(const int16_t *s, int n, int step, uint32_t tag)
{
    static uint32_t last;
    int d = dma_index();
    uint32_t ahead, w0, now = ticks();

    if (!audio || d < 0)
        return 0;
    ahead = (wr - (uint32_t)d) & (RING - 1);
    if (now - last > NEW_OVER_MS * TICKS_PER_MS) {
        wr = ((uint32_t)d + AHEAD) & (RING - 1) & ~1u;
        play_stats.overs++;
    } else if (ahead < AHEAD_MIN || ahead > AHEAD_MAX) {
        wr = ((uint32_t)d + AHEAD) & (RING - 1) & ~1u;
        play_stats.resets++;
    }
    w0 = wr;
    for (int i = 0; i < n; i++) {
        uint32_t w = (uint32_t)(uint16_t)s[i] << 16 | tag << 8;

        ring[wr] = w;
        ring[wr + 1] = w;
        wr = (wr + 2) & (RING - 1);
        for (int k = 1; k < step; k++) {
            ring[wr] = ring[wr + 1] = 0;
            wr = (wr + 2) & (RING - 1);
        }
    }
    clean(w0, 2 * (uint32_t)(n * step));
    last = now;
    play_stats.samples += (uint32_t)n;
    return n;
}

int play_audio_put(const int16_t *s, int n)
{
    return put(s, n, 1, 1);
}

int play_tx_put(const int16_t *s, int n, int step)
{
    return put(s, n, step, 2);
}

int play_ahead_ms(void)
{
    int d = dma_index();

    if (!audio || d < 0)
        return 0;
    return (int)(((wr - (uint32_t)d) & (RING - 1)) / 96);     /* 96 words a ms: 48 kHz, two slots */
}

/* SSIF0 and its DMA from the ring's start */
static void start(void)
{
    /* written back to memory, where the DMA reads it */
    clean(0, RING);

    pins_function(2, 1u << 11, 4);      /* P2_11: SSIF0's transmit data */
    SSICR = SSICR_I2S;
    SSIFCR = SSIFCR_RST;
    SSISR = 0;

    CHCTRL = CHCTRL_CLREN | CHCTRL_SWRST;
    N0SA = (uint32_t)ring;
    N0DA = SSIFTDR;
    N0TB = sizeof ring / 2;
    N1SA = (uint32_t)(ring + RING / 2);
    N1DA = SSIFTDR;
    N1TB = sizeof ring / 2;
    CHCFG = CHCFG_TX;
    CHITVL = 0;
    CHEXT = 0;
    DMARS4 = (DMARS4 & 0x0000FFFFu) | DMARS_SSIF0_TX << 16;
    CHCTRL = CHCTRL_SETEN;

    SSIFCR = SSIFCR_TIE;
    SSICR = SSICR_I2S | SSICR_TEN;
    play_stats.on = 1;
}

void play_stop(void)
{
    audio = 0;
    SSICR = SSICR_I2S;
    SSIFCR = SSIFCR_RST;
    CHCTRL = CHCTRL_CLREN | CHCTRL_SWRST;
    play_stats.on = 0;
}

/* every 10 ms (the dsp task): the next half armed, the DMA kept going */
void play_poll(void)
{
    if (!play_stats.on)
        return;
    if (!(CHSTAT & CHSTAT_EN)) {        /* too late: both halves sent */
        play_stats.restarts++;
        if (audio) {
            memset(ring, 0, sizeof ring);
            start();
        } else {
            play_start();
        }
        return;
    }
    if (audio) {                        /* what the DMA sent: silence */
        int d = dma_index();

        if (d >= 0) {
            uint32_t n = ((uint32_t)d - zeroed) & (RING - 1);

            for (uint32_t i = 0; i < n; i++)
                ring[(zeroed + i) & (RING - 1)] = 0;
            clean(zeroed, n);
            zeroed = (uint32_t)d;
        }
    }
    if (!(CHCFG & CHCFG_REN)) {         /* switched halves: arm the next */
        CHCTRL = CHCTRL_CLREND | CHCTRL_CLRTC;
        CHCFG |= CHCFG_REN | CHCFG_DEM;
        play_stats.halves++;
    }
    play_stats.ssisr = SSISR;
    play_stats.chstat = CHSTAT;
    play_stats.crsa = CRSA;
}

/* The round trip (the SHARC's echo on, status DB000060): the word the DMA
 * is sending now, less the newest count the SHARC sent back in SSIF3's
 * slot 0, in words (two a 48 kHz frame, 10.4 us each); -1 if no echo
 * came. CRSA runs a few words ahead of the line (SSIF0's FIFO), and the
 * newest SSIF3 word is up to a FIFO's worth old: about 0.1 ms either way
 * at most. */
int play_lag(void)
{
    uint32_t w[4], s, cpsr;
    int n, tx;

    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
    __asm__ volatile("cpsid i" ::: "memory");
    s = CRSA;
    n = scope_newest(w, 4);
    if (!(cpsr & 0x80))
        __asm__ volatile("cpsie i" ::: "memory");
    tx = (int)((s - (uint32_t)ring) / 4);
    for (int i = n - 1; i >= 0; i--)
        if ((w[i] >> 24) == 0xA5)
            return (tx - (int)(w[i] >> 8 & (RING - 1)) + RING) % RING;
    return -1;
}
