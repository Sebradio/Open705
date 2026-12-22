/* The RF path: the port-6 serial chain and the receive-path switches.
 *
 * The stock firmware sets the front end with serial frames bit-banged on
 * port 6 (docs/ic705/DSP.md, "Port 6 serial outputs"): P6_0 data, P6_1
 * clock, and one strobe per chain:
 *
 *   P6_2  40-bit frame, latched by a high pulse: preamp, ATT, TX/RX path,
 *         HF band-pass filters, V/UHF band lines
 *   P6_5  24-bit frame, latched the same way: the V/UHF band
 *   P6_3  DAC 1, 8 channels, a chip select (low during the frame)
 *   P6_6  DAC 2, the same
 *
 * Bits go out LSB first, byte 0 first: data with the clock low, then the
 * clock high [FW 0x2011EC88]. A DAC frame is 12 bits: the channel + 1 (4
 * bits, LSB first), then the value MSB first [FW 0x2011ED38]. The stock
 * firmware lets DMA write PSR6 at a timer's pace; here the CPU does it, 5 us
 * per half bit (settle()).
 *
 * Receive-path switches on port 3 (service manual p85): P3_13 RXS (high
 * whenever receiving in the stock firmware), P3_14 VRXS (high in the VHF
 * broadcast band), P3_15 URXS (UHF). */
#include "board.h"
#include "pins.h"
#include "rf.h"

#define PSR(n)      REG32(0xFCFE3100 + 4 * (n))

#define P6_DATA     (1u << 0)
#define P6_CLOCK    (1u << 1)

static const uint16_t strobe[] = {
    [RF_FRAME40] = 1u << 2, [RF_FRAME24] = 1u << 5, [RF_DAC1] = 1u << 3, [RF_DAC2] = 1u << 6,
};

/* After each pin change: the write out of the bus (read back), then 5 us.
 * Slow on purpose: about 100 kHz, well inside what any of the chain's
 * chips (shift registers, DACs) take; a frame is rare. */
static void settle(void)
{
    uint32_t t0;

    (void)P(6);
    t0 = ticks();
    for (int n = 0; ticks() - t0 < 30 && n < 100000; n++)  /* 30 ticks = 5 us */
        __asm__ volatile("" ::: "memory");
}

void rf_pins(void)
{
    /* idle levels first, as the stock firmware leaves them: data, clock
     * and the latch strobes low, the DAC chip selects high */
    PSR(6) = 0x006F0048;
    pins_gpio(6, 0x006F);
    PM(6) &= ~0x006F;

    PSR(3) = 0xE0002000;                /* RXS high, VRXS and URXS low */
    pins_gpio(3, 0xE000);
    PM(3) &= ~0xE000;
}

/* DAC 1 and DAC 2 power-on / output-enable setup words (codes 9, 12 and 15
 * with 00, FF, FF). On a short power-off/on cycle these serial DACs on the
 * PA-A unit can wake up in power-down or glitch during relay switching,
 * dropping RX sensitivity by ~56 dB across HF/VHF/UHF even when channel
 * writes succeed [HW, 2026-12-22]. 1 ms spacing guarantees clean latching. */
void rf_dac_setup(void)
{
    for (int d = RF_DAC1; d <= RF_DAC2; d++) {
        rf_dac(d, 8, 0x00);
        delay_ms(1);
        rf_dac(d, 11, 0xFF);
        delay_ms(1);
        rf_dac(d, 14, 0xFF);
        delay_ms(1);
    }
}

/* What the stock firmware sends on the chain at power-on, before any band
 * [VM, decoded from the port-6 pins, 2026-12-10]: both frames zero; all
 * latching relays reset to V/UHF; on each DAC the codes 9, 12 and 15
 * (beyond the 8 channels: its set-up) with 00, FF, FF, then every channel 0.
 * Relay pulses are staggered and sent BEFORE DAC setup so energizing all 9
 * PA-A coils at once cannot brown-out/reset DAC 1 & DAC 2. */
void rf_init(void)
{
    static const uint8_t zero[5];
    static const uint8_t lpf_lo_rst[3] = { 0x00, 0x00, 0x55 };  /* LPF 0..3 reset coils */
    static const uint8_t lpf_hi_rst[3] = { 0x00, 0x55, 0x00 };  /* LPF 4..6 + TX/RX reset coils */
    static const uint8_t vuhf_path[3]  = { 0x02, 0x00, 0x00 };  /* HF/V-UHF relay -> V/UHF */

    delay_ms(20);                       /* PA/RF rails & DAC /CS settle after power-on */
    rf_frame(RF_FRAME40, zero);
    rf_frame(RF_FRAME24, zero);
    rf_frame(RF_FRAME24, lpf_lo_rst);
    delay_ms(15);
    rf_frame(RF_FRAME24, lpf_hi_rst);
    delay_ms(15);
    rf_frame(RF_FRAME24, vuhf_path);
    delay_ms(15);
    rf_frame(RF_FRAME24, zero);
    delay_ms(10);
    rf_dac_setup();
    for (int d = RF_DAC1; d <= RF_DAC2; d++)
        for (int c = 0; c < 8; c++)
            rf_dac(d, c, 0);
}

void rf_rx_path(int vrxs, int urxs)
{
    PSR(3) = 0xE0000000u | 1u << 13 | (vrxs ? 1u << 14 : 0) | (urxs ? 1u << 15 : 0);
}

static void bits(const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) {
        PSR(6) = (uint32_t)(P6_DATA | P6_CLOCK) << 16 | (b[i / 8] >> (i % 8) & 1);
        settle();
        PSR(6) = (uint32_t)P6_CLOCK << 16 | P6_CLOCK;
        settle();
    }
    PSR(6) = (uint32_t)(P6_DATA | P6_CLOCK) << 16;
    settle();
}

void rf_frame(int which, const uint8_t *b)
{
    uint32_t s = strobe[which];

    bits(b, which == RF_FRAME40 ? 40 : 24);
    PSR(6) = s << 16 | s;               /* latch */
    settle();
    PSR(6) = s << 16;
    settle();
}

void rf_dac(int which, int channel, uint8_t value)
{
    uint32_t s = strobe[which];
    uint8_t rev = 0, b[2];

    for (int i = 0; i < 8; i++)
        rev |= (value >> i & 1) << (7 - i);
    b[0] = (uint8_t)((channel + 1) | rev << 4);
    b[1] = rev >> 4;
    PSR(6) = s << 16;                   /* chip select */
    settle();
    bits(b, 12);
    PSR(6) = s << 16 | s;
    settle();
}
