/* Receiving: the main DSP's words, the RF path and the sub-CPU's frequency,
 * together. 30 kHz .. 30 MHz, 74.8 .. 200 MHz and 400 .. 470 MHz, in
 * LSB, USB, CW, RTTY, AM, FM and WFM (76 .. 108 MHz).
 *
 * Every value here is what the stock firmware (E1.40) sends, read in the
 * emulator (2026-12-09, trace wfm1.txt): the "FM RADIO" key of the band
 * stack, then F-INP to 88.0, 90.5, 98.1, 102.3 and 107.9 MHz. Between
 * those only three things changed: the DSP frequency word, DAC 2 channel 2
 * and the sub-CPU's frequency. Except DAC 2 channel 2, which is per radio
 * and was found on the air (wfm_tune_dac()). docs/ic705/DSP.md, "WFM
 * broadcast receiving on the radio", has the whole sequence.
 *
 * The other bands and modes: DSP.md "Every band record" and "Mode".
 *
 * The sub-CPU link belongs to the task that polls it (the gui task, for
 * the keys and the backlight), so radio_set() only leaves the frequency
 * for it; that task calls radio_sub_apply(). */
#include "adc.h"
#include "board.h"
#include "dsp.h"
#include "eeprom.h"
#include "lib.h"
#include "log.h"
#include "pins.h"
#include "radio.h"
#include "rf.h"
#include "scope_rx.h"
#include "sublink.h"
#include "bt.h"
#include "charger.h"
#include "call_rx.h"

static void cmd(uint32_t w);            /* below, with the status words */
static void status_words(void);
static void send_ctcss_words(int mode);
static int key_resend;                  /* below, with CW keying */
static void scope_window(uint32_t hz);  /* below, with the scope */

#define SCOPE_TOP_HZ 32256000u          /* what the ADC sees: 0 .. 64.512 MHz / 2 */
#define SCOPE_MIX_HZ 25000000u          /* from here up the front end mixes down */

/* Our FPGA on trial is running (fpga/rtl/rx_scope.sv): remote/dsp_cmd.c
 * sets it before radio_restart(), which then tells the SHARC (1A word) */
int radio_fpga_ours;
static int scope_force;                 /* the next window goes out anyway */


static void words(const uint32_t *w, int n)
{
    for (int i = 0; i < n; i++)
        cmd(w[i]);
}

/* After the versions, as the stock firmware goes on [VM]: three words at
 * once, 020001A0 0.45 s later, then the saved state (the second block,
 * DSP.md "RSPI3 words after boot") 2.5 s after that. The state here is the
 * emulator's: CW at 14.104 MHz; radio_tune() then switches to WFM. */
/* The GPIO outputs the stock firmware drives while receiving and ours did
 * not (pin registers compared, stock in WFM in the emulator against ours on
 * the radio, 2026-12-10) [VM]. Names from the service manual p85 where the
 * text could be placed [SM]; what most of them do is open, and the speaker
 * amplifier's enable may be among them. With IRQs off: port 5 is shared with
 * the sub-CPU link of another task. */
static void stock_outputs(void)
{
    static const struct { uint8_t port; uint16_t high, low; } out[] = {
        { 1, 0x0030, 0 },               /* P1_4, P1_5 */
        { 4, 0x1000, 0x0200 },          /* P4_12 ESTA high; P4_9 SCTXS low. Not
                                           P4_10/11, low in stock with its BT off:
                                           BTPWS, BTRST are bt.c's (low here, they
                                           cut the module started before this) */
        { 5, 0, 0xF801 },               /* P5_0 TRAS, P5_11..15 low */
        { 7, 0x4000, 0 },               /* P7_14 DSP_PD (the C5517) high */
        { 9, 0, 0xFF00 },               /* P9_8..15 low */
        { 10, 0, 0x0034 },              /* P10_2 STBYDS, P10_4, P10_5 BATTDS low */
        { 11, 0x0007, 0 },              /* P11_0..2 high */
    };

    __asm__ volatile("cpsid i" ::: "memory");
    for (unsigned i = 0; i < sizeof out / sizeof out[0]; i++) {
        uint16_t m = out[i].high | out[i].low;

        pins_gpio(out[i].port, m);
        P(out[i].port) = (P(out[i].port) & ~m) | out[i].high;
        PM(out[i].port) &= ~m;
    }
    __asm__ volatile("cpsie i" ::: "memory");
}

/* REFV: the reference oscillator's trim [SM p77/p82/p85; stock FW
 * 0x2011B418; HW 2026-12-12]. P8_14 (function 6: PWM2G of the PWM timer)
 * goes through a low-pass to VCONT of the 64.512 MHz TCXO (X411), the
 * reference of every synthesizer. Stock: PWM timer on (STBCR3 bit 0
 * clear), PWM2's period 0x1FF, PWBTCR F7, PWBFR_2G the trim (G+0x35E:
 * 0xFF with a blank EEPROM; updated by 0x2011B458), the counter started
 * (PWCR_2 bit 3), then the pin.
 *
 * Held low as a GPIO, as we did before, the radio was some 9 ppm low
 * (4 kHz at 438.5 MHz, against a DM-32): FM voice did not mind, M17 did
 * not decode (its 9 kHz wide signal half outside the receiver's channel
 * filter). High: about 6 ppm high. With 0xFF: within about 0.4 kHz at
 * 438.5 MHz, and M17 decodes on UHF and VHF. Where stock keeps this
 * radio's own trim (an EEPROM calibration) is open; ours comes from
 * SET > Function > REF Adjust (app/refcal.c: against CHU or WWV), kept in
 * SETTINGS.BIN and set at the start (main.c), or by hand (console "tx
 * ref"). [HW, 2026-12-12: this radio's own trim in stock's EEPROM is 0x12E
 * (read in the emulator with the radio's EEPROM: stock writes it to PWBFR_2G
 * as it is, on every band); against WWV 5 MHz ours came to 0x137, and
 * 438.5 MHz then read +21 Hz on a DM-32 where stock read -27 Hz. An earlier
 * 0xD4 came from a local oscillator's harmonic taken for WWV.] */
#define STBCR3_     REG8(0xFCFE0420)    /* bit 0: the PWM timer stopped */
#define PWM_BASE    0xFCFF5000
#define PWBTCR      REG8(PWM_BASE + 0x06)
#define PWCR_2      REG8(PWM_BASE + 0xE0)
#define PWPR_2      REG8(PWM_BASE + 0xE4)
#define PWCYR_2     REG16(PWM_BASE + 0xE6)
#define PWBFR_2G    REG16(PWM_BASE + 0xEE)
#define REF_TRIM_DEFAULT 0xFF           /* of 0x1FF */

int radio_ref = REF_TRIM_DEFAULT;

void radio_ref_trim(int v)
{
    radio_ref = v < 0 ? 0 : v > 0x1FF ? 0x1FF : v;
    PWBFR_2G = (uint16_t)radio_ref;
}

static void ref_start(void)
{
    STBCR3_ &= (uint8_t)~0x01;          /* the PWM timer's clock on */
    (void)STBCR3_;
    PWCR_2 = 0;
    PWPR_2 = 0;
    PWCYR_2 = 0x1FF;
    PWBFR_2G = (uint16_t)radio_ref;
    PWBTCR = 0xF7;
    PWCR_2 |= 0x08;                     /* count */
    pins_function(8, 1u << 14, 6);      /* P8_14: PWM2G */
}

static int bt_src_sent = -1, bt_out_sent = -1;  /* bt_audio_words(), below */
static int mic_sent = -1;               /* the MIC GAIN the 58 word last had (mic_word); -1 none */

/* The words the stock firmware sends the SHARC after its version replies,
 * up to the receiver's first state; again after each restart.
 *
 * The two waits are stock's (0.45 s, then 0.5 s after 020001A0). Our
 * SHARC program (DSPPROG.BIN, src/dsp) does nothing with 12 and 02 words and
 * 30/31 only set the scope's span, so with it they are short: 10 ms, a
 * margin for 020001A0, which may be for the FPGA. Stock's program (the
 * flash's, when DSPPROG.BIN did not start) keeps stock's waits. */
static void dsp_words(void)
{
    const uint32_t gap1 = dsp_from_sd ? 250 : 450, gap2 = dsp_from_sd ? 300 : 500;

    static const uint32_t after_versions[] = { 0x12000000, 0x30000500, 0x3100CB33 };
    static const uint32_t state[] = {
        0x01000201, 0x01001201, 0x00400306, 0x020001A6, 0x11000258, 0x130226F8,
        0x20429C3C, 0x22020213, 0x2300FF03, 0x24078080, 0x27003700, 0x4057BDEF,
        0x4201C222, 0x43003C00, 0x44000000, 0x45800000, 0x50808036, 0x51808064,
        0x52808033, 0x572B2B00, 0x30000502, 0x01005201, 0x01845651, 0x01845650,
        0x01845E50,
    };

    words(after_versions, 3);
    delay_ms(gap1);
    cmd(0x020001A0);
    delay_ms(gap2);
    words(state, sizeof state / sizeof state[0]);
    bt_src_sent = bt_out_sent = -1;     /* a new SHARC program: tell it again */
    mic_sent = -1;
}

static void tx_calibration(void);
static void rx_calibration(void);

/* Bluetooth audio (bt.c), what the SHARC was last told: the transmit
 * audio's source (word 7B: 0 the microphone, 2 the headset) and where
 * the receive audio goes (word 77: bit 0 speaker, bit 1 headset). -1:
 * not yet, or the SHARC restarted. radio_audio_out: 0 automatic (the
 * headset alone while its audio link is up, else the speaker), 1
 * speaker, 2 headset, 3 both. */
volatile int radio_audio_out;
/* ask the sub-CPU for its readings (ALCL) while transmitting; console
 * "tx readings on|off": under test whether its wake-ups upset BTHOP */
volatile int radio_sub_readings = 1;

/* The source by the PTT that started the transmission (tx_poll()): 0 the
 * microphone's, 2 the headset's; -1 none (by the headset's audio link).
 * Before, the headset's link alone chose: with a headset connected the
 * microphone was not heard even in FM [HW, the user, 2026-12-12]. */
static int ptt_src = -1;

static void bt_audio_words(void)
{
    int src = ptt_src >= 0 ? ptt_src : bt.audio ? 2 : 0;
    int out = radio_audio_out ? radio_audio_out : bt.audio ? 2 : 1;

    if (!bt.audio && out == 2)
        out = 1;                        /* no headset: not silence */
    if (src != bt_src_sent) {
        cmd(0x7B000000u | (uint32_t)src);
        bt_src_sent = src;
        LOGI("TX audio from the %s", src ? "Bluetooth headset" : "microphone");
    }
    if (out != bt_out_sent) {
        cmd(0x77000000u | (uint32_t)out);
        bt_out_sent = out;
    }
}

/* Stock's AF knob, with a headset connected and its AF output "headset
 * only" (stock's default), turns the headset's own AF gain; with "headset
 * and speaker" the AF gain, which the headset then follows [FW 0x2002F2CC,
 * 0x200109D8; the 52 word, 0x2011A85C]. Ours: the headset alone (word 77,
 * 2) is "headset only". */
int radio_af_is_bt(void)
{
    return bt_out_sent == 2;
}

void radio_init(void)
{
    /* the microphone's PTT (P5_5, MICPTT, ptt_poll()): a GPIO input, its
     * input buffer on. It is off after reset, and nothing before us need
     * have turned it on: without it PPR(5) reads 0 and the PTT does
     * nothing (an IC-705E with an HM-243, issue #14) [HW] */
    pins_gpio(5, 1u << 5);
    pins_input(5, 1u << 5);
    stock_outputs();
    ref_start();
    rf_pins();
    rf_init();
    dsp_words();
    if (radio_fpga_ours)
        cmd(0x1A000001u);               /* the SHARC: our FPGA's formats */
    tx_calibration();
    rx_calibration();
    radio.rf_gain = 255;                /* as 2300FF03 above */
    radio.bt_volume = 0x33;             /* as 52808033 above */
    radio.smeter = -1;                  /* no status word yet */
}

/* ------------------------------------------------------------ the front end */

/* The stock firmware's 29 band records (0x20307A9C, 24 bytes each; DSP.md
 * "Bands"), by their lower edge. The front end follows the record the
 * frequency falls in, so tuning past an edge switches filters on its own,
 * as the stock firmware does. What each record puts on port 6 and port 3
 * was read in the emulator with one frequency per record (DSP.md "Every
 * band record", 2026-12-10) [VM]. */
static const uint32_t band_from[29] = {
       30000,   1600000,   2000000,   3400000,   4700000,   6000000,   6900000,
     7300001,   8000000,  11000000,  13900000,  14350001,  15000000,  20000000,
    20900000,  21450001,  22000000,  25000000,  26000000,  30000000,  33000000,
    40000000,  45000000,  50000000,  60000000,  74800000, 108000000, 137000000,
   400000000,
};
#define BAND_TOP 470000000u              /* the last record ends here */

/* Records 0..24 (to 74.8 MHz) take the HF path: the HF band-pass and
 * low-pass filters, RXS alone; from 25 MHz (record 17) up a local
 * oscillator mixes it to the IF first. 25..28 are VHF and UHF. Records
 * 19..24 (30..74.8 MHz) were read in the emulator once its sub-CPU
 * reported the radio's diode-matrix model code (71 4d 70): with 00 00 00
 * stock refused them (2026-12-15) [VM]. */
#define HF_TOP_BAND 24

/* HF band-pass filter: byte 1 of the 40-bit frame, record byte 17 [VM] */
static const uint8_t hf_bpf[HF_TOP_BAND + 1] = {
    0x0E, 0x46, 0x2A, 0x62, 0x62, 0x62, 0x1C, 0x1C, 0x1C, 0x1C,
    0x54, 0x54, 0x54, 0x54, 0x38, 0x38, 0x38, 0x38, 0x38,
    0x38, 0x38, 0xF0, 0xF0, 0xF0, 0xF0,
};

static int band_of(uint32_t hz)
{
    int b = -1;

    if (hz < band_from[0] || hz >= BAND_TOP)
        return -1;
    for (int i = 0; i < 29 && hz >= band_from[i]; i++)
        b = i;
    return b;
}

int radio_can_tune(uint32_t hz)
{
    int b = band_of(hz);

    /* 19..24 (30 .. 74.8 MHz): the emulator's stock firmware refused them,
     * so their front end is not known yet. 200 .. 400 MHz, which stock does
     * not receive, is open: band record 27's front end (the 144 MHz path),
     * to see what comes through */
    return b >= 0;
}

/* DAC 2 channel 2: the tuning voltage of a tracking band-pass filter in
 * front of the receiver, per radio. Wrong by a few tens of steps and the
 * signal is gone.
 *
 * The emulator's stock firmware, with a blank EEPROM, used 0x10 at 76.5,
 * 0x40 at 88.0, 0x6E at 98.1, 0x82 at 102.3, 0x9C at 107.9 MHz [VM]. On
 * the user's radio those are 0x1C..0x2B too high: swept by hand with two
 * stations, 2026-12-10, the quietest audio was at 0x2A for 89.5 MHz and
 * 0x56 for 102.1 MHz, each about +-0x10 wide [HW]. So the stock firmware
 * takes it from the radio's calibration in the EEPROM (not found yet); here
 * a straight line through the two points, 3.5 steps per MHz. "dsp dac 2 2
 * VALUE" tries other values on the air. */
static uint8_t clamp_dac(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static uint8_t wfm_tune_dac(uint32_t khz)
{
    return clamp_dac(0x2A + ((int)khz - 89500) * 35 / 10000);
}

/* ------------------------------------------------ the receiver's calibration
 *
 * Stock's calibration struct, 0x203EBD97 in its RAM, is the EEPROM's
 * 0x3FD00 (see CAL_PO below). Three parts of it belong to the receiver,
 * read once by rx_calibration(). The groups there are by frequency:
 * 0 below 25 MHz, 1 to 74.8 MHz, 2 to 400 MHz, 3 from 400 MHz (band_group).
 *
 * - 0x3FD00, CAL_SMETER: the S-meter, per group three 16-bit words,
 *   little-endian: the DSP's S-meter field at S0, S9 and S9+60 dB
 *   (radio_smeter_scaled below; DSP.md "The S-meter table"). On the user's radio
 *   052 0CA 1FF, 051 0BD 1F3, 05F 0CD 1FD, 05B 0C6 1F6; blank-EEPROM
 *   stock's defaults are in cal_sm[] [HW, VM].
 * - 0x3FE0C, CAL_RXGAIN: per group three bytes. The first two are the
 *   receiver's gain as stock gives it to its DSP in the 27 word (bits
 *   15..8): the first without a preamp (OFF or ATT), the second with one
 *   (P.AMP1 or P.AMP2; on V/UHF always). The third is not known. Blank
 *   EEPROM: 4a 37 20, 38 31 26, 72 37 2d, 68 41 2d, the 27 words stock
 *   sends there (DSP.md "Preamp"); the user's radio: 48 31 20, 3a 32 26,
 *   7f 32 2d, 89 48 2d, and stock sent 27004800 on 14.1 MHz with no
 *   preamp and at 435 MHz, 27003200 on 98.1 MHz [VM, the radio's EEPROM in
 *   the emulator, 2026-12-12]. Stock's DSP multiplies the signal's
 *   amplitude by it before its S-meter's log (0x12BE36: 103.68 log10(g x
 *   amplitude x k) + 363.58) [stock DSP code]. Ours does not, so the
 *   correction is made here: see radio_smeter_scaled().
 * - 0x3FE7E, CAL_TRACK: the V/UHF tracking filters, DAC 2 channels 2 and
 *   3, at 108, 146, 200 MHz and then 400, 435, 470 MHz. The user's radio
 *   72 29, 9f 81, dd e0, 97 43, c2 66, fc 8d. Stock goes in straight
 *   lines between them: its sweep in the emulator (400..470 and 118..174
 *   MHz, every 5 or 10 MHz) matched within one step [VM]. */
#define CAL_SMETER 0x3FD00
#define CAL_RXGAIN 0x3FE0C
#define CAL_TRACK  0x3FE7E

static uint16_t cal_sm[4][3] = {        /* blank-EEPROM stock's [VM] */
    { 0x03D, 0x0FC, 0x22E }, { 0x039, 0x0F9, 0x228 },
    { 0x075, 0x0D5, 0x207 }, { 0x06F, 0x0C3, 0x1F4 },
};
static uint8_t cal_gain[4][2] = {       /* [no preamp, preamp] */
    { 0x4A, 0x37 }, { 0x38, 0x31 }, { 0x72, 0x37 }, { 0x68, 0x41 },
};
static uint8_t cal_track[6][2];         /* ch2, ch3 at at[] in vuhf_tune_dacs */
static int cal_track_ok;                /* cal_track read, no FF in it */

/* the group of band record @band (band_from[] below): stock's by the
 * frequency, 25 MHz up in group 1 [FW] */
static int band_group(int band)
{
    return band <= 16 ? 0 : band <= 24 ? 1 : band <= 27 ? 2 : 3;
}

/* the 27 word's gain byte for @band with preamp @pre */
static uint8_t rx_gain(int band, int pre)
{
    int g = band_group(band);

    return cal_gain[g][g >= 2 || pre <= RADIO_PAMP2];
}

/* 103.68 log10(@num / @den), rounded: what a gain of @num instead of
 * @den moves stock's S-meter field. Integers only (no FPU here): log2 in
 * 16.16 fixed point, bit by bit, then 103.68 log10(2) = 31.2108. */
static int field_shift(int num, int den)
{
    uint32_t x = (uint32_t)(((uint64_t)num << 16) / (uint32_t)den);
    int32_t l = 0;

    while (x >= 2u << 16) {
        x >>= 1;
        l += 1 << 16;
    }
    while (x < 1u << 16) {
        x <<= 1;
        l -= 1 << 16;
    }
    for (int32_t b = 1 << 15; b; b >>= 1) {
        x = (uint32_t)((uint64_t)x * x >> 16);
        if (x >= 2u << 16) {
            x >>= 1;
            l += b;
        }
    }
    int64_t n = (int64_t)l * 312108;    /* 31.2108 x 10^4 */
    int64_t d = (int64_t)10000 << 16;

    return (int)((n + (n >= 0 ? d / 2 : -d / 2)) / d);
}

/* Our DSP's S-meter field was set to read what stock's does on the user's
 * radio at 98.1 MHz WFM (dsp/status.c, SM_OFFSET), where stock's DSP had
 * the gain byte 0x32 [VM]. Stock's field moves 103.68 log10(g / 0x32)
 * from there with the byte g of the band it is on; ours stays. */
#define GAIN_REF 0x32

static int cal_shift[4][2];             /* field_shift(cal_gain, GAIN_REF) */

static void rx_calibration(void)
{
    uint8_t b[24];

    if (eeprom_read(CAL_SMETER, b, 24) == 0) {
        for (int g = 0; g < 4; g++) {
            uint16_t x[3];

            for (int i = 0; i < 3; i++)
                x[i] = (uint16_t)(b[6 * g + 2 * i] | b[6 * g + 2 * i + 1] << 8);
            /* a blank or broken row keeps the default */
            if (x[0] < x[1] && x[1] < x[2] && x[2] <= 0x3FF)
                memcpy(cal_sm[g], x, sizeof x);
        }
    }
    if (eeprom_read(CAL_RXGAIN, b, 12) == 0)
        for (int g = 0; g < 4; g++)
            if (b[3 * g] && b[3 * g] != 0xFF && b[3 * g + 1] && b[3 * g + 1] != 0xFF) {
                cal_gain[g][0] = b[3 * g];
                cal_gain[g][1] = b[3 * g + 1];
            }
    if (eeprom_read(CAL_TRACK, b, 12) == 0) {
        cal_track_ok = 1;
        for (int i = 0; i < 12; i++)
            if (b[i] == 0xFF)
                cal_track_ok = 0;
        if (cal_track_ok)
            memcpy(cal_track, b, 12);
    }
    for (int g = 0; g < 4; g++)
        for (int p = 0; p < 2; p++)
            cal_shift[g][p] = field_shift(cal_gain[g][p], GAIN_REF);
    LOGI("RX cal: S-meter %03x %03x %03x / %03x %03x %03x / %03x %03x %03x / %03x %03x %03x",
         cal_sm[0][0], cal_sm[0][1], cal_sm[0][2], cal_sm[1][0], cal_sm[1][1], cal_sm[1][2],
         cal_sm[2][0], cal_sm[2][1], cal_sm[2][2], cal_sm[3][0], cal_sm[3][1], cal_sm[3][2]);
    LOGI("RX cal: gain %02x %02x / %02x %02x / %02x %02x / %02x %02x (S-meter %d %d / %d %d / %d %d / %d %d), tracking %s",
         cal_gain[0][0], cal_gain[0][1], cal_gain[1][0], cal_gain[1][1],
         cal_gain[2][0], cal_gain[2][1], cal_gain[3][0], cal_gain[3][1],
         cal_shift[0][0], cal_shift[0][1], cal_shift[1][0], cal_shift[1][1],
         cal_shift[2][0], cal_shift[2][1], cal_shift[3][0], cal_shift[3][1],
         cal_track_ok ? "from the EEPROM" : "not in the EEPROM: defaults");
}

/* Above 108 MHz two tracking filters, DAC 2 channels 2 and 3: a straight
 * line through the radio's two CAL_TRACK points either side of @khz (the
 * end ones carried on past the ends), rounded. Without them, the
 * emulator's blank-EEPROM values: 118.5 MHz a5 36, 145.0 b8 74, 433.0
 * b6 88 [VM], a line through the VHF two, the UHF one as it is. */
static void vuhf_tune_dacs(uint32_t khz, uint8_t *ch2, uint8_t *ch3)
{
    static const int at[6] = { 108000, 146000, 200000, 400000, 435000, 470000 };

    if (cal_track_ok) {
        int p = khz >= 400000 ? 3 : 0;          /* the band's first point */
        int i = p + ((int)khz >= at[p + 1]);    /* the segment: p..p+1 or p+1..p+2 */
        int span = at[i + 1] - at[i], d = (int)khz - at[i];
        uint8_t *v = ch2;

        for (int c = 0; c < 2; c++, v = ch3) {
            int y0 = cal_track[i][c], y1 = cal_track[i + 1][c];
            int n = (y1 - y0) * d;

            *v = clamp_dac(y0 + (n + (n >= 0 ? span / 2 : -span / 2)) / span);
        }
        return;
    }
    if (khz >= 400000) {
        *ch2 = 0xB6;
        *ch3 = 0x88;
        return;
    }
    *ch2 = clamp_dac(0xA5 + ((int)khz - 118500) * 19 / 26500);
    *ch3 = clamp_dac(0x36 + ((int)khz - 118500) * 62 / 26500);
}

/* P.AMP / ATT kept per band record (0..28):
 *   - HF/50/70 MHz (0..24): P.AMP1, P.AMP2, OFF, ATT (40-bit frame)
 *   - VHF/UHF (25..28):     P.AMP ON / OFF (24-bit frame byte 0: bit 4 VHF, bit 3 UHF;
 *                           from stock 705E140 0x2011f708 / table 0x2030c088)
 * 0 in band_pre[] means "not chosen yet": stock default. */
static uint8_t band_pre[29];

void radio_preamp_restore(const uint8_t pre[29])
{
    if (pre)
        memcpy(band_pre, pre, sizeof band_pre);
}

void radio_preamp_snapshot(uint8_t out[29])
{
    if (out)
        memcpy(out, band_pre, sizeof band_pre);
}

int radio_band_is_vuhf(void)
{
    return radio.band > HF_TOP_BAND;
}

static uint8_t vuhf_f24_b0(int band, int pre)
{
    uint8_t b0 = band == 25 ? 0x80 : band == 28 ? 0x20 : 0x40;

    if (pre == RADIO_PAMP1 || pre == RADIO_PAMP2)
        b0 |= (uint8_t)(band == 28 ? 0x08 : 0x10);
    return b0;
}

static int preamp_of(int band)
{
    if (band < 0 || band >= 29)
        return RADIO_PAMP_OFF;
    if (band > HF_TOP_BAND) {
        if (!band_pre[band])
            return RADIO_PAMP1;         /* V/UHF default: P.AMP ON */
        return band_pre[band] - 1 <= RADIO_PAMP2 ? RADIO_PAMP1 : RADIO_PAMP_OFF;
    }
    if (!band_pre[band])
        return band >= 9 ? RADIO_PAMP1 : RADIO_PAMP_OFF;
    return band_pre[band] - 1;
}

/* The 40-bit frame's first three bytes on HF for @band with @pre (DSP.md
 * "Port 6 serial outputs", 14.1 MHz) [VM]:
 *   P.AMP1  c0 54 4c    byte 0 bits 7 and 6
 *   P.AMP2  a0 54 4c    byte 0 bits 7 and 5
 *   OFF     00 55 4c    byte 1 bit 0: the preamp bypassed
 *   ATT     10 55 0c    byte 0 bit 4 the attenuator in, byte 2 bit 6 clear
 * Byte 1's other bits are the band-pass filter, byte 2 is 54 below 1.6 MHz.
 * Bytes 2..4 from 25 MHz up, per record (stock, P.AMP1/2) [VM]:
 *   17, 18 (25..30)   4c a1 51        21, 22 (40..50)   62 21 41
 *   19, 20 (30..40)   4c 21 51        23 (50..60)       62 91 41
 *                                     24 (60..74.8)     61 91 41 */
static void hf_frame(int band, int pre, uint8_t *f40)
{
    static const uint8_t b0[RADIO_PREAMPS] = { 0xC0, 0xA0, 0x00, 0x10 };
    uint8_t b2 = band == 0 ? 0x54 : band <= 20 ? 0x4C : band <= 23 ? 0x62 : 0x61;

    f40[0] = b0[pre];
    f40[1] = (uint8_t)(hf_bpf[band] | (pre >= RADIO_PAMP_OFF));
    f40[2] = (uint8_t)(b2 & (pre == RADIO_ATT ? ~0x40 : 0xFF));
    f40[3] = band <= 16 ? 0x48 : band <= 18 ? 0xA1 : band <= 22 ? 0x21 : 0x91;
    f40[4] = band <= 16 ? 0x32 : band <= 20 ? 0x51 : 0x41;
}

/* The DSP hears only "preamp in" or "out" (also for ATT): the 27 word with
 * the radio's gain byte for that (rx_gain; blank-EEPROM stock 27003700 and
 * 27004A00, 27004100 on 430 MHz, DSP.md "preamp") [VM]. Our DSP does not
 * use it; radio_smeter_scaled() makes the S-meter's correction instead. */
static uint32_t preamp_word(int band, int pre)
{
    return 0x27000000 | (uint32_t)rx_gain(band, pre) << 8;
}

/* The PA unit's latching relays, on the 24-bit frame (three 74HC4094 on
 * PASTB, service manual p92). Read at the pins in the emulator, stock
 * 705E140, every HF band record and the V/UHF bands (2026-12-10) [VM]:
 *
 * - Six HF low-pass filters, each a relay with a set and a reset coil:
 *   LPF 0..3 set 0x80, 0x20, 0x08, 0x02 of byte 2 and reset the bit below
 *   it (0x40, 0x10, 0x04, 0x01); LPF 4, 5 the same with 0x80 / 0x20 of
 *   byte 1, LPF 6 (30..74.8 MHz) 0x08 of byte 1. Which LPF each band
 *   record uses is hf_lpf[] below.
 * - One relay between the HF and the V/UHF path: byte 0 bit 2 to HF,
 *   bit 1 to V/UHF.
 *
 * A coil only gets a pulse, ORed onto the frame's resting value: between
 * two HF filters, reset the old one 4.5 ms, both 7 ms, set the new one
 * 4.5 ms; V/UHF to HF, bit 2 for 7 ms, with the set coil 11 ms, bit 2
 * again 14 ms; HF to V/UHF, bit 1 with the old filter's reset coil 13 ms.
 * Then the resting value again. rf_init()'s power-on "02 55 55" resets
 * every filter and puts the path on V/UHF, so without these pulses no HF
 * filter is ever in: the HF antenna is cut off and only leakage is heard
 * (the "very low HF and AM sensitivity" of the first HF version). */
static const uint8_t hf_lpf[HF_TOP_BAND + 1] = {
    0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5,
    5, 6, 6, 6, 6, 6,
};

static int lpf_in = -1;                 /* the HF filter set; -1: none, path on V/UHF */

static void relay_frame(const uint8_t *rest, uint32_t coils, int ms)
{
    uint8_t f[3];

    for (int i = 0; i < 3; i++)
        f[i] = (uint8_t)(rest[i] | coils >> (8 * i));
    rf_frame(RF_FRAME24, f);
    if (ms)
        delay_ms(ms);
}

/* the coil bits (byte 0 in bits 7..0, byte 1 in 15..8, byte 2 in 23..16)
 * of LPF @n's set coil; its reset coil is the next bit down */
static uint32_t lpf_set_coil(int n)
{
    return n < 4 ? 0x800000u >> (2 * n) : 0x8000u >> (2 * (n - 4));
}

static void switch_relays(int lpf, const uint8_t *rest)
{
    if (lpf == lpf_in)
        return;
    if (lpf >= 0 && lpf_in >= 0) {              /* HF to HF */
        uint32_t off = lpf_set_coil(lpf_in) >> 1, on = lpf_set_coil(lpf);

        relay_frame(rest, off, 5);
        relay_frame(rest, off | on, 7);
        relay_frame(rest, on, 5);
    } else if (lpf >= 0) {                      /* V/UHF to HF */
        relay_frame(rest, 0x04, 7);
        relay_frame(rest, 0x04 | lpf_set_coil(lpf), 11);
        relay_frame(rest, 0x04, 14);
    } else {                                    /* HF to V/UHF */
        relay_frame(rest, 0x02 | lpf_set_coil(lpf_in) >> 1, 14);
    }
    relay_frame(rest, 0, 0);
    lpf_in = lpf;
}

#define TX_DRIVE 0x00                   /* DAC 1 channel 0: the least drive */

/* the receive set-up front_end() last sent, for transmit to go back to */
static uint8_t rx_f40[5], rx_f24[3], rx_dac2[2], rx_dac2_ch4 = 0xFF;

/* The 40- and 24-bit frames, the DACs and RXS/VRXS/URXS for @band, at @hz */
static void front_end(int band, uint32_t hz)
{
    uint8_t f40[5], f24[3] = { 0x40, 0, 0 };
    uint8_t ch2 = 0xFF, ch3 = 0xFF, ch4 = 0xFF;
    int pre = preamp_of(band);

    if (band <= HF_TOP_BAND) {                  /* HF path: fixed band-pass filters */
        hf_frame(band, pre, f40);
        /* DAC 2 channel 4 from 25 MHz up: a3 on 28.5; on 50.1 bd, 55 c4,
         * 70.2 b6 (65 kept 55's); ff from 30 to 50 MHz [VM] */
        if (band >= 17 && band <= 18)
            ch4 = 0xA3;
        else if (band >= 23)
            ch4 = hz < 54000000 ? 0xBD : hz < 68000000 ? 0xC4 : 0xB6;
        rf_rx_path(0, 0);
    } else {                                    /* VHF (25..27) and UHF (28) */
        f40[0] = 0x10;
        f40[1] = 0xF1;
        f40[2] = 0x21;
        f40[3] = band == 28 ? 0x12 : 0x14;
        f40[4] = band == 28 ? 0x7A : 0x4A;
        f24[0] = vuhf_f24_b0(band, pre);
        if (band == 25)
            ch2 = wfm_tune_dac(hz / 1000);
        else
            vuhf_tune_dacs(hz / 1000, &ch2, &ch3);
        rf_rx_path(band != 28, band == 28);
    }
    radio.preamp = pre;
    if (band != radio.band) {
        /* channel 0: the transmit drive level (DSP.md "RF power"). Stock
         * holds 0x93 there (RF POWER 50 %; its lowest power point seen was
         * 0x3F); ours 0, the least there is, until transmit is tried
         * without a dummy load. Channel 1 (0x61 in stock's transmit) is
         * left 0, channel 2 as stock. */
        static const uint8_t dac1[8] = { TX_DRIVE, 0x00, 0x44, 0, 0, 0, 0, 0 };

        rf_frame(RF_FRAME40, f40);
        rf_frame(RF_FRAME24, f24);
        switch_relays(band <= HF_TOP_BAND ? hf_lpf[band] : -1, f24);
        rf_dac_setup();
        for (int c = 0; c < 8; c++)
            rf_dac(RF_DAC1, c, dac1[c]);
        for (int c = 0; c < 8; c++)
            if (c < 2 || c > 4)
                rf_dac(RF_DAC2, c, 0);
        rf_dac(RF_DAC2, 4, ch4);
        cmd(preamp_word(band, pre));
    }
    rf_dac(RF_DAC2, 2, ch2);                    /* tracking: every frequency */
    rf_dac(RF_DAC2, 3, ch3);
    memcpy(rx_f40, f40, sizeof rx_f40);
    memcpy(rx_f24, f24, sizeof rx_f24);
    rx_dac2[0] = ch2;
    rx_dac2[1] = ch3;
    rx_dac2_ch4 = ch4;
}

/* Quietly re-enable DAC 1 & DAC 2 (setup codes 9, 12, 15) and re-latch the
 * active RX front-end frames & DAC channels without touching relays or
 * muting audio. Guards against any boot-time PA-A rail transient leaving
 * DAC1/DAC2 powered down (~56 dB RX attenuation across HF/VHF/UHF). */
void radio_rf_refresh(void)
{
    static const uint8_t dac1[8] = { TX_DRIVE, 0x00, 0x44, 0, 0, 0, 0, 0 };

    if (!radio.rx || radio_tx.on || radio.band < 0)
        return;
    rf_dac_setup();
    rf_frame(RF_FRAME40, rx_f40);
    rf_frame(RF_FRAME24, rx_f24);
    for (int c = 0; c < 8; c++)
        rf_dac(RF_DAC1, c, dac1[c]);
    for (int c = 0; c < 8; c++)
        if (c < 2 || c > 4)
            rf_dac(RF_DAC2, c, 0);
    rf_dac(RF_DAC2, 2, rx_dac2[0]);
    rf_dac(RF_DAC2, 3, rx_dac2[1]);
    rf_dac(RF_DAC2, 4, rx_dac2_ch4);
}

/* ------------------------------------------------------------ the modes */

/* The words the stock firmware sends for each mode, from its MODE screen at
 * 14.1036 MHz, and for each filter and AGC (DSP.md "Mode", "Filter
 * passband", "AGC"; WFM from "WFM broadcast receiving") [VM].
 *   - The 02 word's low nibble says the demodulator group, with bit 2 set
 *     below 25 MHz: SSB 4, AM 5, CW/FM/RTTY 6. From 25 MHz up (where the
 *     local oscillator mixes) without it: USB 020001A0 on 28.5 and 50.1,
 *     020001A4 on 7.1, FM 020001A2 on 144 MHz [VM, 2026-12-15].
 *   - 00 40 dd 06: dd is the demodulator (SSB 01, CW/AM/FM 03, RTTY 09)
 *     with NB 0x40, NR 0x20, auto notch 0x10. WFM sends none.
 *   - 20 / 21: the filter's passband, FIL1..3 (SSB: two wider before
 *     them). 22: the mode code twice and
 *     the TX bandwidth; FM's FIL2 and FIL3 are FM-N, code 0B.
 *   - 23 carries the RF gain in byte 2 and the AGC in the low byte: the
 *     time constant's index - 1 (0.1, 0.2, 0.3, 0.5, 0.8, 1.2, 1.6, 2.0,
 *     2.5, 3.0, 4.0, 5.0, 6.0, 7.0 s). FAST / MID / SLOW per mode: SSB
 *     0.3/2.0/6.0 s and AM 3.0/5.0/7.0 s measured; CW and RTTY 0.1/0.5/1.2 s
 *     from the MID measured and Icom's defaults [inferred]; FM only FAST.
 *   - The digital voice modes: FM's words, FIL1 (15 kHz: the DSP filters
 *     the channel itself), with our own mode codes in 22 (src/dsp/rx.h:
 *     0x20 D-STAR .. 0x26 NXDN 9600), which stock's DSP program does not
 *     have. Ours reads the code and runs that mode's receiver [HW: DMR]. */
static const struct {
    uint8_t group;                      /* the 02 word's low bits, HF */
    uint8_t dem;                        /* the 00 word's demodulator bits; 0 none */
    uint8_t agc[3];                     /* 23's low byte: FAST, MID, SLOW */
    uint32_t bfo;                       /* 11 */
    uint32_t filter[RADIO_FILTERS];     /* 20 / 21: widest first; 0 none */
    uint32_t code, code_narrow;         /* 22; FIL2 and FIL3 when they differ */
    uint32_t w42;                       /* 42; 0 none */
} modes[RADIO_MODES] = {
    [RADIO_LSB]  = { 4, 0x01, { 0x02, 0x07, 0x0C }, 0x11000000,
                     { 0x20C280C8, 0x20C280A0, 0x20C28078, 0x20C2986C, 0x20C2B060 }, 0x22010113, 0, 0x4201C222 },
    [RADIO_USB]  = { 4, 0x01, { 0x02, 0x07, 0x0C }, 0x11000000,
                     { 0x208280C8, 0x208280A0, 0x20828078, 0x2082986C, 0x2082B060 }, 0x22000013, 0, 0x4201C222 },
    [RADIO_CW]   = { 6, 0x03, { 0x00, 0x03, 0x05 }, 0x11000258,
                     { 0x2042983C, 0x2103C20A, 0x2103C205 }, 0x22020213, 0, 0x4201C222 },
    [RADIO_RTTY] = { 6, 0x09, { 0x00, 0x03, 0x05 }, 0x1100084D,
                     { 0x2042D088, 0x210DD20A, 0x210DD205 }, 0x22040413, 0, 0x4221C222 },
    [RADIO_AM]   = { 5, 0x03, { 0x09, 0x0B, 0x0D }, 0x11000000,
                     { 0x200118B4, 0x20019078, 0x2002083C }, 0x220A0A13, 0, 0x4201C222 },
    [RADIO_FM]   = { 6, 0x03, { 0x00, 0x00, 0x00 }, 0x11000000,
                     { 0x21000027, 0x2100001D, 0x21000017 }, 0x220C0C13, 0x220B0B13, 0x4201C222 },
    [RADIO_WFM]  = { 2, 0, { 0x00, 0x00, 0x00 }, 0x11000000, { 0 }, 0x22000F13, 0, 0 },
#define DV_MODE(code) { 6, 0x03, { 0x00, 0x00, 0x00 }, 0x11000000, \
                        { 0x21000027, 0, 0 }, 0x22000013 | (code) << 16 | (code) << 8, 0, 0x4201C222 }
    [RADIO_DV]     = DV_MODE(0x20),
    [RADIO_DMR]    = DV_MODE(0x21),
    [RADIO_YSF]    = DV_MODE(0x22),
    [RADIO_P25]    = DV_MODE(0x23),
    [RADIO_M17]    = DV_MODE(0x24),
    [RADIO_NXDN48]   = DV_MODE(0x25),
    [RADIO_NXDN96]   = DV_MODE(0x26),
    [RADIO_TETRA]    = DV_MODE(0x27),
    [RADIO_POCSAG]   = DV_MODE(0x28),
    [RADIO_APRS]     = DV_MODE(0x29),
    [RADIO_ACARS]    = DV_MODE(0x2A),
    [RADIO_VDL2]     = DV_MODE(0x2B),
#undef DV_MODE
};

/* the digital voice modes: with our DSP program (from the card), whose
 * armlink.c is their front end; stock's would fall back to WFM there */
static int dv_ready(int mode)
{
    return dsp_from_sd;
}

int radio_mode_ok(int mode, uint32_t hz)
{
    if (mode < 0 || mode >= RADIO_MODES || !radio_can_tune(hz))
        return 0;
    if (mode == RADIO_CWR)
        return 0;                       /* its mode code is not known yet */
    if (RADIO_MODE_DV(mode))
        return dv_ready(mode);
    /* every mode anywhere the radio tunes (WFM too, which stock keeps to the
     * broadcast band): the dial keeps the mode across the bands */
    return 1;
}

/* Each mode keeps its filter and its AGC, as the stock firmware does. Its
 * AGC: 0 is "not chosen yet", MID. */
static uint8_t mode_agc[RADIO_MODES];

/* ------------------------------------------------ the receive filter
 *
 * Each mode keeps its own filter: a width, the twin PBT and a shape (set
 * in the filter popup, app/radio_ui.c). The twin PBT, as stock's: two
 * filters of that width, each moved by its PBT; what passes is where they
 * overlap, so the two turned together move the passband, turned apart
 * narrow it from either side. The DSP is sent the passband's edges, in
 * the 20 word (src/dsp/main.c receiver_word); our DSP program designs its
 * low-pass from them at run time (src/dsp/filt.c), so any width will do,
 * and the shape in our own 70 word. The presets are stock's FIL1..3 widths
 * (in SSB two wider before them, for eSSB, issue #31).
 *
 * Where the passband lies, the PBT at 0:
 *   SSB      about 1500 Hz, as stock's three are (0-3000, 300-2700,
 *            600-2400); wider than 3 kHz, from 0
 *   CW       about the pitch (600 Hz, the 11 word); RTTY about 2210 Hz,
 *            between mark and space, as stock's narrow filters (21 words)
 *   AM, FM   -w/2 .. w/2 about the carrier
 *   DV       the preset's own 21 word
 * The defaults are stock's (the PBT at 0, FM's three widths). With our DSP
 * there is room to experiment: AM's PBT, any FM width with its PBT and
 * shape (the 71 word carries edges the 20 word cannot). With stock's: FM
 * its three presets, no PBT on AM or FM. FM narrower than 15 kHz is FM-N. */
struct filter_range {
    uint16_t min_hz, max_hz, step_hz;   /* step 0: the presets only */
    uint16_t pbt_max, pbt_step;         /* each PBT +-; 0: none */
    uint16_t centre;                    /* Hz, the passband's middle, PBT 0 (SSB: see above) */
    uint8_t side;                       /* the 20 word's byte 2, high bits */
    uint8_t shape;                      /* 1: SHARP / SOFT (our DSP) */
    uint16_t preset[RADIO_FILTERS];     /* Hz, widest first, as modes[].filter[]; 0 none */
};

static const struct filter_range ranges[RADIO_MODES] = {
    [RADIO_LSB]  = { 300, 5000, 50, 1200, 50, 1500, 0xC0, 1, { 5000, 4000, 3000, 2400, 1800 } },
    [RADIO_USB]  = { 300, 5000, 50, 1200, 50, 1500, 0x80, 1, { 5000, 4000, 3000, 2400, 1800 } },
    [RADIO_CW]   = { 50, 3600, 50, 1000, 50, 600, 0x40, 1, { 1200, 500, 250 } },
    [RADIO_CWR]  = { 50, 3600, 50, 1000, 50, 600, 0x40, 1, { 1200, 500, 250 } },
    [RADIO_RTTY] = { 50, 2700, 50, 1000, 50, 2210, 0x40, 1, { 2400, 500, 250 } },
    [RADIO_AM]   = { 200, 10000, 200, 5000, 100, 0, 0x00, 1, { 9000, 6000, 3000 } },
    [RADIO_FM]   = { 3000, 30000, 500, 5000, 500, 0, 0x00, 1, { 15000, 10000, 7000 } },
#define DV_RANGE { 0, 0, 0, 0, 0, 0, 0, 0, { 15000 } }
    [RADIO_DV] = DV_RANGE, [RADIO_DMR] = DV_RANGE, [RADIO_YSF] = DV_RANGE, [RADIO_P25] = DV_RANGE,
    [RADIO_M17] = DV_RANGE, [RADIO_NXDN48] = DV_RANGE, [RADIO_NXDN96] = DV_RANGE,
    [RADIO_TETRA] = { 0, 0, 0, 0, 0, 0, 0, 0, { 25000 } },
    [RADIO_POCSAG] = DV_RANGE,
    [RADIO_APRS] = DV_RANGE,
    [RADIO_ACARS] = { 0, 0, 0, 0, 0, 0, 0, 0, { 10000 } },
    [RADIO_VDL2]  = { 0, 0, 0, 0, 0, 0, 0, 0, { 25000 } },
#undef DV_RANGE
};

/* as chosen; hz 0: not chosen yet, the default (stock's FIL2; FM FIL1) */
static struct radio_filter mode_filt[RADIO_MODES];

static int presets_of(int mode)
{
    int n = 0;

    while (n < RADIO_FILTERS && ranges[mode].preset[n])
        n++;
    return n;
}

/* the widest @mode can have: stock's DSP program has never been seen with
 * more than 3.6 kHz, so with it no more than that */
static int max_hz(int mode)
{
    const struct filter_range *r = &ranges[mode];

    return !dsp_from_sd && r->max_hz > 3600 ? 3600 : r->max_hz;
}

/* AM and FM's experiments, our DSP's only: stock's has FM's presets and
 * no PBT about a carrier */
static int step_of(int mode)
{
    return !dsp_from_sd && mode == RADIO_FM ? 0 : ranges[mode].step_hz;
}

static int pbt_max_of(int mode)
{
    return !dsp_from_sd && !ranges[mode].centre && mode != RADIO_LSB && mode != RADIO_USB
           ? 0 : ranges[mode].pbt_max;
}

int radio_filter_range(int mode, struct radio_filter_range *out)
{
    const struct filter_range *r;
    int n;

    if (mode < 0 || mode >= RADIO_MODES || !(n = presets_of(mode)))
        return 0;                       /* WFM: none */
    r = &ranges[mode];
    out->min_hz = r->min_hz;
    out->max_hz = max_hz(mode);
    out->step_hz = step_of(mode);
    out->pbt_max = pbt_max_of(mode);
    out->pbt_step = r->pbt_step;
    out->shape = r->shape && dsp_from_sd;
    out->presets = n;
    for (int i = 0; i < n; i++)
        out->preset[i] = r->preset[i];
    return 1;
}

/* @v within +-@max, on @step */
static int pbt_clamp(int v, int max, int step)
{
    v = v < -max ? -max : v > max ? max : v;
    return (v + (v < 0 ? -1 : 1) * step / 2) / step * step;
}

/* @f within @mode's range: the width on its steps (or a preset), each PBT
 * on its steps, and the two no further apart than leaves 50 Hz between
 * them (PBT1 gives way) */
static void filter_clamp(int mode, struct radio_filter *f)
{
    const struct filter_range *r = &ranges[mode];
    int n = presets_of(mode), hz = f->hz, p1 = f->pbt1, p2 = f->pbt2, preset = -1;
    int step = step_of(mode), pbt_max = pbt_max_of(mode);

    for (int i = 0; i < n; i++)
        if (hz == r->preset[i])
            preset = i;
    if (!step) {                        /* DV; FM with stock's DSP: a preset */
        if (preset < 0)
            hz = r->preset[mode == RADIO_FM ? 0 : n - 1];
    } else if (preset < 0 || hz > max_hz(mode)) {
        hz = (hz + step / 2) / step * step;
        hz = hz < r->min_hz ? r->min_hz : hz > max_hz(mode) ? max_hz(mode) : hz;
    }
    if (!pbt_max)
        p1 = p2 = 0;
    else {
        p1 = pbt_clamp(p1, pbt_max, r->pbt_step);
        p2 = pbt_clamp(p2, pbt_max, r->pbt_step);
        if (p1 - p2 > hz - 50)
            p1 = p2 + (hz - 50) / r->pbt_step * r->pbt_step;
        else if (p2 - p1 > hz - 50)
            p1 = p2 - (hz - 50) / r->pbt_step * r->pbt_step;
    }
    f->hz = (uint16_t)hz;
    f->pbt1 = (int16_t)p1;
    f->pbt2 = (int16_t)p2;
    f->soft = r->shape && f->soft ? 1 : 0;
}

/* @mode's filter as it is, its default if none chosen yet */
static struct radio_filter filter_of(int mode)
{
    struct radio_filter f = mode_filt[mode];
    int n = presets_of(mode);

    if (!f.hz && n)
        f.hz = ranges[mode].preset[mode == RADIO_FM || n < 3 ? 0 : n - 2];
    if (n)
        filter_clamp(mode, &f);
    return f;
}

int radio_filter_get(int mode, struct radio_filter *f)
{
    if (mode < 0 || mode >= RADIO_MODES || !presets_of(mode))
        return 0;
    *f = filter_of(mode);
    return 1;
}

/* a / b to the nearest, either sign (b > 0) */
static int div_round(int a, int b)
{
    return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b);
}

int radio_filter_edges(int mode, const struct radio_filter *f, int *lo, int *hi)
{
    const struct filter_range *r = &ranges[mode];
    int w = f->hz, l, h;

    if (mode == RADIO_LSB || mode == RADIO_USB) {
        l = 1500 - w / 2;
        if (l < 0)
            l = 0;                      /* wider than 3 kHz: from 0 */
        h = l + w;
    } else {                            /* CW, RTTY about their centre; AM, FM, DV about 0 */
        l = r->centre - w / 2;
        h = r->centre + w / 2;
        if (r->centre && l < 0)
            l = 0, h = w;
    }
    /* the twin PBT: where the two moved filters overlap */
    l += f->pbt1 > f->pbt2 ? f->pbt1 : f->pbt2;
    h += f->pbt1 < f->pbt2 ? f->pbt1 : f->pbt2;
    if (r->centre || mode == RADIO_LSB || mode == RADIO_USB) {
        if (l < 0)
            l = 0;                      /* not past the carrier */
        if (h > 6375)
            h = 6375;                   /* the 20 word's top: 0xFF x 25 Hz */
        if (h < l + 50)
            h = l + 50;
    }
    l = div_round(l * 2, 25) * 25 / 2;  /* the word's steps: 12.5 Hz low ... */
    h = div_round(h, 25) * 25;          /* ... 25 Hz high */
    *lo = l;
    *hi = h;
    return 1;
}

/* the 20 / 21 word for @f in @mode. Stock's own word where it has one (a
 * preset, the PBT at 0): its DSP program has seen only those; DV always,
 * FM with stock's DSP. Otherwise the edges, in 12.5 Hz (low, signed, from
 * 0x280) and 25 Hz (high), as far as they go: our DSP has them whole in
 * the 71 word after. FM's wider ones: its widest preset. */
static uint32_t filter_word(int mode, const struct radio_filter *f)
{
    const struct filter_range *r = &ranges[mode];
    int n = presets_of(mode), lo, hi, l;

    for (int i = 0; i < n; i++)
        if (f->hz == r->preset[i] && (!step_of(mode) || (!f->pbt1 && !f->pbt2 && !dsp_from_sd)))
            return modes[mode].filter[i];
    if (mode == RADIO_FM)
        return modes[mode].filter[0];
    radio_filter_edges(mode, f, &lo, &hi);
    lo = lo < -8000 ? -8000 : lo;       /* the 20 word's: 0x280 back to 0 */
    hi = hi < 0 ? 0 : hi > 6375 ? 6375 : hi;
    l = 0x280 + div_round(lo * 2, 25);
    return 0x20000000 | (uint32_t)(r->side | (l >> 8 & 3)) << 16 | (uint32_t)(l & 0xFF) << 8 |
           (uint32_t)(hi / 25 & 0xFF);
}

static int agc_of(int mode)
{
    if (mode == RADIO_FM || mode == RADIO_WFM || RADIO_MODE_DV(mode))
        return RADIO_AGC_FAST;
    return mode_agc[mode] ? mode_agc[mode] - 1 : RADIO_AGC_MID;
}

int radio_func_ok(int func, int mode)
{
    if (func == RADIO_FUNC_PREAMP)
        return radio.band >= 0 && radio.band < 29;      /* HF/50/70 + VHF/UHF */
    if (RADIO_MODE_DV(mode))
        return 0;                       /* none of the rest: the DSP's receiver does it all */
    switch (func) {
    case RADIO_FUNC_NB:     return mode != RADIO_FM && mode != RADIO_WFM;
    case RADIO_FUNC_NR:     return mode != RADIO_WFM;
    case RADIO_FUNC_NOTCH:  return mode == RADIO_LSB || mode == RADIO_USB || mode == RADIO_AM ||
                                   mode == RADIO_FM;
    case RADIO_FUNC_AGC:    return mode != RADIO_FM && mode != RADIO_WFM;
    case RADIO_FUNC_FILTER: return mode != RADIO_WFM;
    default:                return 0;
    }
}

/* the 01 word: bit 11 the audio on (the squelch open), bit 0 set in WFM
 * as the stock firmware keeps it, clear in the other modes (DSP.md, "Mute
 * while switching": 0184xx51 around a change, 0184xx50 after) [VM].
 * Bit 14: the stock firmware sends it both ways on HF (01841E50 after a
 * band change, 01845E50 after transmitting); here without it the USB
 * audio went silent (-96.7 dBFS at 680 kHz AM) [HW, 2026-12-10], so set. */
static uint32_t audio_word(int open)
{
    return (open ? 0x01845E50u : 0x01845650u) | (radio.mode == RADIO_WFM);
}

/* the mute pulse the stock firmware sends after a preamp or filter change */
static void mute_pulse(void)
{
    cmd(audio_word(radio.squelch_open) | 1);
    cmd(audio_word(radio.squelch_open));
}

/* 00 40 dd 06 for @mode with NB, NR and the auto notch where the mode has them */
static uint32_t func_word(int mode)
{
    uint32_t dd = modes[mode].dem;

    if (radio.nb && radio_func_ok(RADIO_FUNC_NB, mode))
        dd |= 0x40;
    if (radio.nr && radio_func_ok(RADIO_FUNC_NR, mode))
        dd |= 0x20;
    if (radio.notch && radio_func_ok(RADIO_FUNC_NOTCH, mode))
        dd |= 0x10;
    return 0x00400006 | dd << 8;
}

/* the filter's 20/21 word, our DSP's 70 (the shape) and 71 (the edges),
 * then 22 (FM-N for FM's narrower ones) */
static void filter_words(int mode, const struct radio_filter *f)
{
    cmd(filter_word(mode, f));
    if (dsp_from_sd && ranges[mode].shape) {
        int lo, hi;

        radio_filter_edges(mode, f, &lo, &hi);
        cmd(0x70000000 | f->soft);
        cmd(0x71000000 | (uint32_t)(div_round(lo * 2, 25) & 0xFFF) << 12 |
            (uint32_t)(div_round(hi * 2, 25) & 0xFFF));
    }
    cmd(f->hz < 15000 && modes[mode].code_narrow ? modes[mode].code_narrow : modes[mode].code);
}

static void mode_words(int mode, int band)
{
    int group = modes[mode].group;
    struct radio_filter f = filter_of(mode);

    if (band >= 17 && mode != RADIO_WFM)
        group &= 3;                     /* from 25 MHz up: no HF bit */
    cmd(0x01845E51);                    /* muted while the DSP changes */
    cmd(0x020001A0 | (uint32_t)group);
    if (modes[mode].dem)
        cmd(func_word(mode));
    /* CW: our DSP at CW PITCH (stock's 600 Hz in the table) */
    cmd(mode == RADIO_CW && dsp_from_sd ? 0x11000000 | (uint32_t)radio_key.pitch : modes[mode].bfo);
    key_resend = 1;                     /* the keyer's words again (radio_key_poll) */
    if (f.hz)
        filter_words(mode, &f);
    else
        cmd(modes[mode].code);          /* WFM */
    if (modes[mode].w42)
        cmd(modes[mode].w42);
    if (RADIO_MODE_DV(mode))
        cmd(mode == RADIO_TETRA ? 0x73010000u : 0x73020602u); /* 48 kHz RX for TETRA, 24 kHz for others */
    else if (mode == RADIO_USB && radio_ft8_on) {
        cmd(0x73020602u);
        cmd(0x63000001u);
    } else {
        cmd(0x63000000u);
    }
    send_ctcss_words(mode);
}

static volatile uint32_t sub_hz, sub_sent = 0xFFFFFFFF;
static volatile int sub_tx, sub_tx_sent = -1;   /* -1 forces RX regs 11..12 write at boot */

/* Sub-CPU register 2: TEMP_PWS always, TDS (the TX LED, bit 1) while
 * transmitting, RDS (the RX LED, bit 0) while something is received
 * (radio_rx_led), and the Bluetooth module's BTHOP / BT_TEST as bt.c wants them
 * (radio_sub2_bt); sent when that changes or the sub-CPU restarted (its
 * outputs back to their defaults). From radio_poll(), and from the
 * Bluetooth task, which switches its module on while the DSP still
 * starts, before radio_poll() runs. Under the link's lock, so the value
 * looked at is the value sent. */
int radio_rx_led(void)
{
    if (sub_tx_sent || radio_tx_waking || !radio.rx)
        return 0;
    if (radio_rf_isolated)
        return call_rx_active();
    return RADIO_MODE_DV(radio.mode) ? call_rx_active() : radio.squelch_open;
}

void radio_sub2_send(void)
{
    static int sent = -1;
    static unsigned blocks;
    uint8_t r2;

    sublink_lock();
    r2 = (uint8_t)(0x04 | ((sub_tx_sent && !radio_tx_waking) ? 0x02 : 0) | radio_rx_led() | radio_sub2_bt);
    if (sublink_stats()->blocks != blocks) {
        blocks = sublink_stats()->blocks;
        sent = -1;
    }
    if (r2 != sent) {
        sublink_write(2, &r2, 1);
        sent = r2;
        radio_sub2_sent = r2;
    }
    sublink_unlock();
}

struct radio_state radio = { .band = -1, .mode = RADIO_WFM, .dup_offset_hz = 600000u };
volatile int radio_scan_mute;

static volatile uint16_t want_ctcss_tx, want_ctcss_rx;
static volatile int want_ctcss_dirty;

void radio_set_ctcss(uint16_t tx_d10, uint16_t rx_d10)
{
    want_ctcss_tx = (tx_d10 >= 500 && tx_d10 <= 3000) ? tx_d10 : 0;
    want_ctcss_rx = (rx_d10 >= 500 && rx_d10 <= 3000) ? rx_d10 : 0;
    radio.ctcss_tx_hz = want_ctcss_tx;
    radio.ctcss_rx_hz = want_ctcss_rx;
    want_ctcss_dirty = 1;
}

static void send_ctcss_words(int mode)
{
    uint16_t tx = (mode == RADIO_FM) ? want_ctcss_tx : 0;
    uint16_t rx = (mode == RADIO_FM) ? want_ctcss_rx : 0;

    if (!dsp_from_sd)
        return;
    cmd(0x64000000u | (uint32_t)tx);
    cmd(0x64010000u | (uint32_t)rx);
}

uint32_t radio_default_offset(uint32_t hz)
{
    if (hz >= 400000000u)
        return 7600000u;                /* 70 cm UHF repeater shift (7.6 MHz) */
    if (hz >= 140000000u)
        return 600000u;                 /* 2 m VHF repeater shift (600 kHz) */
    if (hz >= 50000000u)
        return 600000u;                 /* 6 m repeater shift */
    if (hz >= 28000000u)
        return 100000u;                 /* 10 m repeater shift */
    return 600000u;
}

uint32_t radio_tx_hz(void)
{
    int d = radio.dup;
    uint32_t hz = radio.hz, off = radio.dup_offset_hz;

    if (d == RADIO_DUP_SPLIT && radio.split_tx_hz)
        return radio.split_tx_hz;
    if (d == RADIO_DUP_MINUS && off && hz > off)
        return hz - off;
    if (d == RADIO_DUP_PLUS && off)
        return hz + off;
    return hz;
}

void radio_set_dup(int dup, uint32_t offset_hz, uint32_t split_tx_hz)
{
    if (dup < RADIO_DUP_OFF || dup > RADIO_DUP_SPLIT)
        dup = RADIO_DUP_OFF;
    radio.dup = dup;
    if (offset_hz > 0 && offset_hz <= 50000000u)
        radio.dup_offset_hz = offset_hz;
    radio.split_tx_hz = split_tx_hz;
}

/* the frequency the receiver is on for the station @hz: with RIT on, @hz
 * plus the offset (the display keeps @hz, as stock) */
uint32_t radio_rx_hz(uint32_t hz)
{
    return radio.rit_on ? (uint32_t)((int32_t)hz + radio.rit) : hz;
}

/* @hz (as shown) in @mode: the front end when the band record changes, the
 * DSP's words when the mode changes, then the frequency, all for where the
 * receiver is (radio_rx_hz); -1 if the radio cannot */
int radio_set(uint32_t shown, int mode)
{
    uint32_t hz = radio_rx_hz(shown);
    int band = band_of(hz);

    if (!radio_mode_ok(mode, hz))
        return -1;
    front_end(band, hz);
    if (mode != radio.mode || band != radio.band || !radio.rx)
        mode_words(mode, band);
    radio.band = band;
    radio.mode = mode;
    radio.filter = filter_of(mode).hz ? filter_of(mode).hz : -1;
    radio.agc = agc_of(mode);
    cmd(0x13000000 | (hz / 100 & 0xFFFFFF));    /* in 100 Hz; the rest: the sub-CPU */
    scope_window(hz);                           /* 12, after 13 as stock */
    radio_rf_gain(radio.rf_gain);               /* 23, with the mode's AGC */
    {
        /* Keep audio muted while scanning or when analog squelch is armed so
         * stepping the VFO / scan does not blast a 20..50 ms noise pop on
         * every step; squelch() opens smoothly once a real signal is seen. */
        int open = !radio_scan_mute && (mode >= RADIO_DV || radio.sql < 127);

        cmd(audio_word(open));
        radio.squelch_open = open;
    }
    radio.rx = 1;
    radio.hz = shown;
    sub_hz = hz;
    if (radio.scope_khz > radio_scope_max_khz())     /* stock's FPGA: the scope */
        radio_scope_span(radio_scope_max_khz());     /* to what it has */
    return 0;
}

/* RIT (DSP.md: stock sends nothing of its own for it, only the receive
 * frequency moves) [VM]: @on 0/1 (-1 as it is), @hz the offset, kept to
 * +-9.99 kHz. The receiver goes there at once. */
void radio_rit(int on, int hz)
{
    int was_on = radio.rit_on, was = radio.rit;

    if (hz > RADIO_RIT_MAX)
        hz = RADIO_RIT_MAX;
    if (hz < -RADIO_RIT_MAX)
        hz = -RADIO_RIT_MAX;
    if (on >= 0)
        radio.rit_on = !!on;
    radio.rit = hz;
    if (radio.rx && radio_set(radio.hz, radio.mode) < 0) {
        radio.rit_on = was_on;          /* past what the receiver covers */
        radio.rit = was;
    }
}

int radio_tune(uint32_t hz)
{
    return radio_set(hz, radio.mode);
}

/* @mode's filter kept (within its range); for the mode the radio is in,
 * radio_poll() sends it */
void radio_filter_put(int mode, const struct radio_filter *f)
{
    struct radio_filter v = *f;

    if (mode < 0 || mode >= RADIO_MODES || !presets_of(mode))
        return;
    filter_clamp(mode, &v);
    mode_filt[mode] = v;
    if (mode == radio.mode)
        radio_want_filter = 1;
}

/* the filter of the mode the radio is in, to the DSP */
static void filter_send(void)
{
    int mode = radio.mode;
    struct radio_filter f = filter_of(mode);

    if (!radio.rx || !f.hz || !radio_func_ok(RADIO_FUNC_FILTER, mode))
        return;
    cmd(0x01845E51);                    /* muted while the DSP changes */
    filter_words(mode, &f);
    cmd(audio_word(radio.squelch_open));
    radio.filter = f.hz;
}

/* AGC FAST / MID / SLOW in the mode the radio is in; FM and WFM: FAST only */
void radio_agc(int a)
{
    int mode = radio.mode;

    if (!radio.rx || a < 0 || a > 2 || !radio_func_ok(RADIO_FUNC_AGC, mode))
        return;
    mode_agc[mode] = (uint8_t)(a + 1);
    radio.agc = a;
    radio_rf_gain(radio.rf_gain);       /* 23: the RF gain and the AGC */
}

/* P.AMP1, P.AMP2, OFF or ATT on HF/50/70 MHz (40-bit frame), and
 * P.AMP ON / OFF on VHF/UHF (24-bit frame byte 0 bits 4..3, stock 0x2011f78c) */
void radio_preamp(int p)
{
    int band = radio.band;

    if (!radio.rx || p < 0 || p >= RADIO_PREAMPS || !radio_func_ok(RADIO_FUNC_PREAMP, radio.mode))
        return;
    if (band <= HF_TOP_BAND) {
        uint8_t f40[5];

        band_pre[band] = (uint8_t)(p + 1);
        hf_frame(band, p, f40);
        rf_frame(RF_FRAME40, f40);
        memcpy(rx_f40, f40, sizeof rx_f40);
    } else {
        p = p <= RADIO_PAMP2 ? RADIO_PAMP1 : RADIO_PAMP_OFF;
        band_pre[band] = (uint8_t)(p + 1);
        rx_f24[0] = vuhf_f24_b0(band, p);
        rf_frame(RF_FRAME24, rx_f24);
    }
    if (preamp_word(band, p) != preamp_word(band, radio.preamp))
        cmd(preamp_word(band, p));
    mute_pulse();
    radio.preamp = p;
}

/* After the SHARC was booted again (another image): its words as after
 * the first boot, then the receiver at @hz in @mode as it was set up (the
 * front end kept what it had: only the DSP forgot). The scope and the
 * volume go again too. */
int radio_restart(uint32_t hz, int mode)
{
    dsp_words();
    if (radio_fpga_ours)
        cmd(0x1A000001u);               /* the SHARC: our FPGA's formats */
    scope_force = 1;
    radio.rx = 0;                       /* radio_set: every mode word again */
    radio.smeter = -1;
    if (radio_set(hz, mode) < 0)
        return -1;
    radio_volume(radio.volume);
    radio_bt_volume(radio.bt_volume);
    if (radio.scope_khz)
        radio_scope_span(radio.scope_khz);
    return 0;
}

/* NB, NR, auto notch: 0 off, 1 on, -1 as it is. They stay set across
 * modes; the 00 word carries them only in the modes that have them. NR
 * on also sends its level, 46 00 00 04, the stock default (DSP.md "NB and
 * NR levels") [VM]. */
void radio_funcs(int nb, int nr, int notch)
{
    int nr_was = radio.nr;

    if (nb >= 0)
        radio.nb = !!nb;
    if (nr >= 0)
        radio.nr = !!nr;
    if (notch >= 0)
        radio.notch = !!notch;
    if (!radio.rx || !modes[radio.mode].dem)
        return;
    cmd(func_word(radio.mode));
    if (radio.nr && !nr_was)
        cmd(0x46000004);
}

/* AF gain 0..255: the low byte of 50 80 80 xx [VM] */
void radio_volume(int v)
{
    if (v < 0)
        v = 0;
    if (v > 255)
        v = 255;
    radio.volume = v;
    cmd(0x50808000 | (uint32_t)v);
}

/* The headset's AF gain 0..255: the low byte of 52 80 80 xx. Stock keeps
 * it beside the AF gain in its settings (0x6D0 after the AF gain's 0x6CF)
 * and sends it there [FW 0x20060A5C, 0x2011A880; VM: 52808033 at the
 * start, the AF output setting switched]. */
void radio_bt_volume(int v)
{
    if (v < 0)
        v = 0;
    if (v > 255)
        v = 255;
    radio.bt_volume = v;
    cmd(0x52808000 | (uint32_t)v);
}

/* RF gain 0..255: the third byte of 23 00 RR AA, the low byte the AGC, 00
 * (AGC-F) in WFM [VM: turning RF GAIN down sent 2300FD00 .. 2300F000 in FM;
 * 245 showed as 96%] */
void radio_rf_gain(int v)
{
    if (v < 0)
        v = 0;
    if (v > 255)
        v = 255;
    radio.rf_gain = v;
    cmd(0x23000000 | (uint32_t)v << 8 | modes[radio.mode].agc[agc_of(radio.mode)]);
}

/* The squelch level, as the stock firmware's SQL byte (DSP.md, "FM
 * squelch"). The DSP gets no word for it; squelch() below opens and closes
 * the audio from the S-meter. */
void radio_sql(int v)
{
    radio.sql = v < 0 ? 0 : v > 255 ? 255 : v;
}

/* ------------------------------------------------------------ status words */

/* The DSP's status words (DSP.md, "Status words"): the ARM sends 80000000
 * and reads with FFFFFFFF; the top nibble is the type. Types 1, 2, 8 and F
 * end the frame, any other is followed by one more word. 00000000 means
 * nothing more. The stock firmware polls every 2.4 ms whether P7_6 asks or
 * not [VM]; on the radio the SHARC answered plain polls with type-1 words
 * (1C600000), about 100 a second polled every 10 ms [HW, 2026-12-10].
 *
 * The stock firmware's RSPI3 state machine [FW 0x20118E68, 0x2011913C,
 * 0x2011EEA8] is copied below, step by step: read_frame(), status_words()
 * and cmd(). Every word to the DSP goes through cmd(). What the radio did
 * with simpler rules [HW, 2026-12-10]: words clocked out with P7_6 low came
 * shifted by bytes, and reading on while P7_6 stayed high stopped the
 * SHARC (status words and audio) until it was started again.
 *
 * Type 1 and 9: bits 25..16 the S-meter (0x100 is S9 on the stock screen,
 * at 14.1 MHz [VM]); type 9 also says the ADC overloads. */
/* On by default; "fm status off" stops the polls (and so the S-meter and
 * the squelch) [HW, 2026-12-10: 10 000 words, the squelch closed and
 * opened, no stop]. */
volatile int radio_status_on = 1;

uint32_t radio_words[RADIO_WORDS];      /* the last words that came, for "fm" */
unsigned radio_words_n;

static void file_word(uint32_t w)
{
    unsigned type = w >> 28;

    radio_words[radio_words_n++ % RADIO_WORDS] = w;
    if (type == 1 && (w >> 26 & 3) == 1 && dsp_from_sd) {
        radio_tx.comp_db10 = (int)(w >> 16 & 0x3FF);  /* ours: COMP's meter (dsp/status.c) */
    } else if (type == 1 && (w >> 26 & 3) == 2 && dsp_from_sd) {
        radio_tx.key_hold = (int)(w >> 16 & 1);       /* ours: BK-IN, the keyer busy */
    } else if (type == 1 || type == 9) {
        radio.smeter = (int)(w >> 16 & 0x3FF);
        radio.ovf = type == 9;
        radio.stereo = type == 1 && dsp_from_sd && (w & 0x8000) != 0;  /* ours: WFM's pilot */
        radio.ctcss_rx_ok = type == 1 && dsp_from_sd && (w & 0x4000) != 0;  /* ours: FM RX CTCSS */
    }
}

/* Counters for "fm": polls sent, polls the SHARC did not answer, commands
 * that had to wait for P7_6 (frames after which P7_6 stayed high: dsp_stale) */
struct radio_link_stats radio_link;

/* One frame, as the stock state machine reads it [FW 0x2011913C, state 6]:
 * a word, then another only while the frame goes on and P7_6 is high.
 * dsp_read() keeps the pause after a frame's last word (dsp.c). */
static void read_frame(void)
{
    for (int n = 0; n < 8; n++) {
        uint32_t w = dsp_read();

        if (w)
            file_word(w);
        if (dsp_frame_ends(w) || !dsp_has_data())
            break;
    }
}

/* A poll [FW 0x20118E68, states 3 to 5]: with P7_6 already high the frame
 * is read at once; else 80000000, and the frame if P7_6 rises within the
 * wait (stock: 5344 ticks, on P7_6's pin interrupt). */
static void status_words(void)
{
    if (!dsp_has_data()) {
        radio_link.polls++;
        dsp_word(0x80000000u);
        if (!dsp_wait_data(300)) {
            radio_link.silent++;
            return;
        }
    }
    read_frame();
}

/* A command word [FW 0x20118E68, state 1]. The stock firmware sends one
 * only while P7_6 is low; with it high it drops the word (its queue sends
 * it again). Here: read the frame that is waiting, give P7_6 up to 2 ms to
 * fall, then send; 960 ticks (about 30 us) before the next transfer. */
static void cmd(uint32_t w)
{
    if (dsp_has_data()) {
        radio_link.waited++;
        read_frame();
        dsp_wait_idle(2000);
    }
    dsp_word(w);
    dsp_pause_us(30);
}

/* @m, our DSP's S-meter field, as stock's S value: through the radio's
 * 3-point table of the group the receiver is on (CAL_SMETER) to 0 at S0,
 * 8191 at S9, 16383 at S9+60 dB, the slope kept past the ends, capped at
 * 17293 [FW 0x200B46D4, 0x200B48F0; DSP.md "The S-meter squelch"]. The
 * band's gain byte first moves @m where stock's DSP would have it. */
int radio_smeter_scaled(int m)
{
    static const int y[3] = { 0, 8191, 16383 };
    int band = radio.band, pre = radio.preamp;
    int g = band < 0 ? 0 : band_group(band);
    const uint16_t *x = cal_sm[g];
    int i, s;

    if (band >= 0)
        m += cal_shift[g][pre <= RADIO_PAMP2];
    i = m < x[1] ? 0 : 1;
    s = y[i] + (m - x[i]) * (y[i + 1] - y[i]) / (x[i + 1] - x[i]);
    return s > 17293 ? 17293 : s;
}

/* The DSP's S-meter field (radio.smeter, 0..0x3FF) in dB over S9, as the
 * stock screen draws it: through the radio's calibration for the band
 * (radio_smeter_scaled: 0 S0, 8191 S9, 16383 S9+60 dB), then 54 dB from S0
 * to S9 and 60 dB above, straight lines [FW; DSP.md "The S-meter
 * table"]. With blank-EEPROM stock's HF table that gives what injected
 * words showed in the emulator at 14.1 MHz: 0x080 about S3.5, 0x0C0 about
 * S6, 0x100 S9, 0x140 +13 dB, 0x200 +50 [VM]. Full scale at +60. */
int radio_smeter_db(int m)
{
    int s = radio_smeter_scaled(m);

    if (s <= 0)
        return -54;
    if (s < 8191)
        return s * 54 / 8191 - 54;
    s = (s - 8191) * 60 / 8192;
    return s > 60 ? 60 : s;
}

/* The squelch, as the stock firmware does it in WFM [FW 0x200B46D4,
 * 0x200B48F0; DSP.md "The S-meter squelch"]. WFM has no noise squelch, so:
 *   - SQL below 127 (50%): always open;
 *   - from 127: open while S > S_T, S_T = (SQL - 127) * 16383 / 128, and
 *     S_T + 364 to open again once closed. S is radio_smeter_scaled().
 * So 50% opens on any signal, about 75% needs S9, 100% about S9+60 dB.
 * Closed: bit 11 of the 01 word clear (audio_word). */
static void squelch(void)
{
    int open = 1;

    /* Not in the digital voice modes: there the audio is the vocoders'
     * (voc_cmd.c), silence without a call. DMR direct sends in one
     * timeslot of two, so the S-meter rose and fell with them and the
     * squelch came and went in the middle of an over [HW, the user,
     * 2026-12-12: "sometimes sound, sometimes none"]. */
    if (radio_scan_mute || (radio_rf_isolated && !RADIO_MODE_DV(radio.mode))) {
        open = 0;
    } else if (radio.sql >= 127 && radio.mode < RADIO_DV) {
        int t = (radio.sql - 127) * 16383 >> 7;

        if (!radio.squelch_open)
            t += 364;
        open = radio.smeter >= 0 && radio_smeter_scaled(radio.smeter) > t;
    }
    if (open && radio.mode == RADIO_FM && radio.ctcss_rx_hz && dsp_from_sd)
        open = radio.ctcss_rx_ok != 0;
    /* Sent on a change, and again every second: a lost 01 word left our
       SHARC's squelch open with the ARM's closed, full FM noise on the
       USB audio until the next PTT [HW, 2026-12-11]. */
    static uint32_t sent_at;

    if (open != radio.squelch_open || ticks() - sent_at > 1000 * TICKS_PER_MS) {
        cmd(audio_word(open));
        radio.squelch_open = open;
        sent_at = ticks();
    }
}

/* The band scope's sweep, @khz across, centred on the station (DSP.md,
 * "Band scope"; FW 0x2011FC24). Two words configure it:
 *   30  bits 23..20 a tag (counts 0..15 round, as stock; the sweeps come back with it, so
 *       scope_rx.c drops those made before), bits 17..8 the span in kHz,
 *       bit 2 set in the first of two words, as stock sends them;
 *   31  bits 8..0 f = 1536 / span (the SHARC's decimation: 1.536 MHz
 *       wide), bits 15..9 18 + ceil(10 log2 f), bit 16 f == 1.
 * Stock in WFM: 30103204 3100881E 30203200, +-25 kHz [VM]. */
static int ceil_10log2(int f)
{
    /* 2^(k/10), k = 0..9, times 1024 */
    static const uint16_t step[10] = { 1024, 1098, 1177, 1261, 1352, 1449, 1553, 1664, 1783, 1911 };
    int n = 0, k = 0;
    uint32_t r;

    while ((f >> (n + 1)) != 0)
        n++;                            /* 2^n <= f < 2^(n+1) */
    r = ((uint32_t)f << 10) >> n;       /* f / 2^n, 1024 .. 2047 */
    while (k < 10 && step[k] < r)
        k++;
    return 10 * n + k;
}

/* The scope's window (DSP.md "Band scope", the 12 word) [FW, VM]:
 * 12 xxxxxx is the window's centre minus the tuned frequency, in Hz,
 * signed 24-bit; 0 in CENTER mode. Stock in FIX mode, window 118.0 ..
 * 119.0 MHz, sent 12F9A466 at 118.916666 and 12D9DA60 at 121.0 MHz, after
 * each 13 word; the 30/31 words stay the span's.
 *
 * FIX here: the window's edges on multiples of the span, so it stays put
 * while the station is in it and moves a whole span when it leaves. */
uint32_t radio_scope_centre(uint32_t hz)
{
    uint32_t span = (uint32_t)radio.scope_khz * 1000, c = hz;

    if (radio.scope_fix && radio.scope_hi > radio.scope_lo)
        c = radio.scope_lo + (radio.scope_hi - radio.scope_lo) / 2;  /* edges by hand */
    else if (radio.scope_fix && span)
        c = hz / span * span + span / 2;
    /* Our FPGA's scope sees what the ADC sees, 0 .. 32.256 MHz: a window
     * reaching past either end is pushed back in whole, the station off its
     * centre (CENTER too; the screen marks it, ui/scope.c). From 25 MHz up
     * the front end mixes the band down, and the ADC sees a station at
     * 25 170 192 Hz + its part below 1 MHz (adc_hz): the window is pushed
     * in there, in the ADC's terms. How wide the front end's IF lets
     * through there is to be seen on the screen. */
    if (radio_fpga_ours && span) {
        int64_t d = hz < SCOPE_MIX_HZ ? 0 : (int64_t)(25170192u + hz % 1000000u) - hz;
        int64_t a = (int64_t)c + d, half = span / 2;

        if (span >= SCOPE_TOP_HZ)
            a = SCOPE_TOP_HZ / 2;
        else if (a < half)
            a = half;
        else if (a > (int64_t)SCOPE_TOP_HZ - half)
            a = (int64_t)SCOPE_TOP_HZ - half;
        c = (uint32_t)(a - d);
    }
    return c;
}

/* Our FPGA's scope (fpga/rtl/scope_set.sv; the SHARC takes 18 and 19 too,
 * src/dsp/scope.c), our own words:
 *   16/17 hhhhhh  the window's centre as the ADC sees it, Hz, 25 bits
 *   18 ss RRRR    the decimation R: samples at 64.512 MHz / R, R chosen so
 *                 the span is at most 1 / 1.25 of that; ss the bits the
 *                 CIC drops, the top bit of R^4 less 6 (fpga/model/scope.py)
 *   19 nnnnnn     the span, 100 Hz
 * The ADC sees a station below 25 MHz where it is; from 25 MHz up at
 * 25 170 192 Hz + its part below 1 MHz (the sub-CPU's FP word, DSP.md),
 * which the window follows. */
static uint32_t adc_hz(uint32_t hz, uint32_t tuned)
{
    if (tuned < SCOPE_MIX_HZ)
        return hz;
    return 25170192u + tuned % 1000000u + (hz - tuned);
}

static void scope_ours_rate(int khz)
{
    uint32_t span = (uint32_t)khz * 1000;
    uint32_t r = (uint32_t)(64512000ull * 4 / 5 / span), n = 0;
    uint64_t r4;

    if (r < 1)
        r = 1;
    if (r > 16384)
        r = 16384;
    r4 = (uint64_t)r * r * r * r;
    while ((1ull << n) < r4)
        n++;                            /* the top bit of R^4 */
    cmd(0x18000000u | (uint32_t)(n > 6 ? n - 6 : 0) << 16 | r);
    cmd(0x19000000u | (span / 100 & 0xFFFFFF));
}

static void scope_ours_centre(uint32_t centre, uint32_t tuned, int force)
{
    static uint32_t sent = 0xFFFFFFFFu;
    uint32_t a = adc_hz(centre, tuned) & 0x1FFFFFF;

    if (a == sent && !force)
        return;
    cmd(0x16000000u | a);               /* bit 24 of the Hz in the 17's bit 0 */
    sent = a;
}

/* The window: stock's 12 word (its centre less the tuned frequency); with
 * our FPGA also its centre as the ADC sees it (scope_ours_centre) */
static void scope_window(uint32_t hz)
{
    static int32_t sent = -1;           /* none yet: 12000000 at boot was 0 */
    int32_t off = (int32_t)(radio_scope_centre(hz) - hz);

    radio.scope_centre = radio_scope_centre(hz);
    if (radio_fpga_ours)
        scope_ours_centre(radio.scope_centre, hz, scope_force);
    scope_force = 0;
    if (off == sent)
        return;
    cmd(0x12000000u | ((uint32_t)off & 0xFFFFFF));
    sent = off;
}

/* CENTER (0) or FIX (1) */
void radio_scope_fix(int fix)
{
    radio.scope_fix = !!fix;
    if (radio.rx)
        scope_window(radio_rx_hz(radio.hz));
}

/* The widest span, kHz: stock's FPGA 1000 (the 30 word's field is 10
 * bits: a wider span spilt into the tag, and the SHARC's sweeps stopped
 * until it restarted, seen with 4096). Ours the whole 0 .. 32.256 MHz the
 * ADC sees (radio_scope_centre). */
int radio_scope_max_khz(void)
{
    return radio_fpga_ours ? (int)(SCOPE_TOP_HZ / 1000) : 1000;
}

void radio_scope_span(int khz)
{
    static int tag;
    int f, k10;

    if (khz < 1)
        return;
    if (khz > radio_scope_max_khz())
        khz = radio_scope_max_khz();
    radio.scope_lo = radio.scope_hi = 0;        /* a span: FIX by spans again */
    k10 = khz > 1000 ? 1000 : khz;      /* the 30 and 31 words: stock's at most */
    f = k10 < 3 ? 511 : 1536 / k10;
    if (f < 1)
        f = 1;
    tag = (tag + 1) & 15;
    cmd(0x30000004u | (uint32_t)tag << 20 | (uint32_t)k10 << 8);
    cmd(0x31000000u | (uint32_t)(f == 1) << 16 | (uint32_t)(18 + ceil_10log2(f)) << 9 | (uint32_t)f);
    if (radio_fpga_ours)
        scope_ours_rate(khz);
    tag = (tag + 1) & 15;
    cmd(0x30000000u | (uint32_t)tag << 20 | (uint32_t)k10 << 8);
    scope_expect_tag(tag);
    radio.scope_khz = khz;
    if (radio.rx)
        scope_window(radio_rx_hz(radio.hz));         /* FIX: the window is the span's */
}

/* From the task that owns the sub-CPU link: the frequency into its
 * registers 6..10, BCD, 10 digits of Hz [VM: "fc 06 01 07 90 fe" for
 * 107.9 MHz]. It works out the front unit's oscillator from it.
 * Transmitting: register 11 bit 0. Stock writes "fc 0b 01 1f fe" when it
 * goes to transmit and "fc 0b 00 10 fe" back (register 12: the readings
 * it asks for; ours stays 3F, all), and the sub then sends the front
 * unit's oscillator again (USART1, FP_STB) [VM, 433 MHz, 2026-12-11]. */
volatile int radio_sub_cmd = -1, radio_sub_reg = -1, radio_sub_val;

/* The sub-CPU sends the frequency on FP_* only when it changes, and so
 * does radio_sub_apply(). An FPGA just configured (our own on trial,
 * fpga/rtl/fp_freq.sv) has not heard it yet: so 1 Hz up once, then the
 * frequency again, and it gets two words, the last the right one. */
static volatile int sub_resend;
static uint32_t sub_resend_until;

void radio_sub_resend(void)
{
    sub_sent = 0xFFFFFFFFu;
    sub_tx_sent = -1;
    sub_resend = 1;
    sub_resend_until = 0;
}

void radio_sub_apply(void)
{
    uint32_t hz = sub_hz;
    uint8_t bcd[5];
    uint32_t v = hz;

    if (radio_sub_cmd >= 0) {           /* by hand (console "tx subcmd") */
        sublink_command((uint8_t)radio_sub_cmd);
        radio_sub_cmd = -1;
    }
    if (radio_sub_reg >= 0) {           /* by hand (console "tx sub") */
        uint8_t v = (uint8_t)radio_sub_val;

        sublink_write((unsigned)radio_sub_reg, &v, 1);
        radio_sub_reg = -1;
    }
    {   /* Register 11 bit 2: "report EXTSPK" once (docs/ic705/SUBCPU.md).
         * It reports the [SP] jack's plug only when it changes and after its
         * own start, not ours: after our APP restarts, block byte 0x35
         * stayed 0 with headphones in [HW, 2026-12-18]. So ask once; bit 0,
         * the transmit state, as it is. */
        static int extspk_asked;

        if (!extspk_asked && sublink_stats()->received > 0) {     /* it is up */
            uint8_t v = (uint8_t)((sub_tx_sent == 1 ? 1 : 0) | 4);

            sublink_write(11, &v, 1);
            extspk_asked = 1;
        }
    }
    if (hz) {
        if (sub_tx) {                   /* never delay or shift a TX tune */
            sub_resend = 0;
        } else if (sub_resend == 1) {
            /* Step 1: send shifted freq and dwell 150 ms so STM32L051 sub-CPU
             * definitely wakes from STOP and processes the change */
            sub_resend = 2;
            sub_resend_until = ticks() + 150 * TICKS_PER_MS;
            if (hz >= 25000000u)
                hz = hz >= 26000000u ? hz - 1000001u : hz + 1000001u;
            else
                hz++;
            v = hz;
        } else if (sub_resend == 2) {
            if ((int32_t)(ticks() - sub_resend_until) < 0)
                hz = 0;                 /* hold shifted freq until dwell expires */
            else {
                sub_resend = 0;         /* Step 2: restore true freq + RX regs 11..12 */
                sub_tx_sent = -1;
            }
        }
        if (hz && hz != sub_sent) {
            for (int i = 4; i >= 0; i--) {
                bcd[i] = (uint8_t)(v % 10 | (v / 10 % 10) << 4);
                v /= 100;
            }
            sublink_write(6, bcd, 5);
            sub_sent = hz;
        }
    }
    if (sub_tx != sub_tx_sent) {        /* transmit: registers 11, 12 (after TX frequency is sent) */
        static const uint8_t on[2] = { 0x01, 0x1F }, off[2] = { 0x00, 0x3F };
        int tx = sub_tx;

        sublink_write(11, tx ? on : off, 2);
        sub_tx_sent = tx;
    }
    radio_sub2_send();
    /* Register 12's bits are requests, each answered once: the sub-CPU
     * measures, puts the reading in its block and clears the bit (its
     * program at 0x08003c58: bit 0 -> ALCL, the ALC level, block 0x27/0x28).
     * Stock asks again and again; while transmitting so do we, about ten
     * times a second. */
    if (sub_tx_sent && radio_sub_readings) {
        static uint32_t asked;
        static const uint8_t all = 0x1F;

        if (ticks() - asked >= 100u * TICKS_PER_MS) {
            asked = ticks();
            sublink_write(12, &all, 1);
        }
    }
}

/* Requests from other tasks (console, dials); the task that owns RSPI3
 * carries them out in radio_poll() */
volatile uint32_t radio_want_hz;
volatile int radio_want_mode = -1;
volatile unsigned radio_want_seq;
volatile int radio_want_volume = -1;
volatile int radio_want_bt_volume = -1;
volatile int radio_want_rf_gain = -1;
volatile int radio_want_scope_khz = -1;
volatile uint32_t radio_want_scope_lo, radio_want_scope_hi;
volatile int radio_want_scope_fix = -1;
volatile int radio_want_rit_on = -1;
volatile int radio_want_rit = RADIO_RIT_NONE;
volatile int radio_want_filter;        /* 1: the filter to send again */
volatile int radio_want_agc = -1;
volatile int radio_want_preamp = -1;
volatile int radio_want_nb = -1, radio_want_nr = -1, radio_want_notch = -1;
volatile int radio_want_fcal = -1;
volatile int radio_want_audio = -1;
volatile int radio_want_net_mic = -1;
volatile int radio_rf_isolated;
void (*volatile radio_net_tx_hook)(int on);

/* ------------------------------------------------------------ transmit */

/* Transmit, as the stock firmware does it on the microphone's PTT, read in
 * the emulator (stock E1.40, FM, 14.1, 145.0 and 433.0 MHz, 2026-12-11;
 * docs/ic705/DSP.md "Transmit") [VM]. In order, with stock's spacing:
 *
 *   on   02 word + bit 12; 35 ms; TRAS (P5_0) high; 4 ms; RXS, VRXS, URXS
 *        (P3_13..15) low; 00 word RX off; 45800000; the sub-CPU's register
 *        11 bit 0 (radio_sub_apply); the 40-bit frame for
 *        transmit (and on V/UHF the 24-bit frame's 40, the tracking DACs
 *        FF); 58000080 (FM); SCTXS (P4_9, to the sub-CPU) high; 2 ms;
 *        00 word + TX (bit 23); on HF a 10 ms pulse on the 24-bit frame's
 *        byte 1 bit 1 (a latching relay's set coil), 00 word + bits 10
 *        and 4 within it; DAC 1 channel 1 (61 HF, 6C VHF, 6A UHF).
 *   off  TRAS low; the sub's register 11 0; 00 word TX without bits 10 and 4; 02 word; 5 ms; SCTXS
 *        low; 00 word RX off; 45800000; 58000000; the 40-bit frame for
 *        receive with the preamp bypassed; on HF the relay's reset coil
 *        (byte 1 bit 0) 11 ms; RXS and its kin back; the receive words
 *        again (radio_set's), DAC 1 channel 1 0.
 *
 * The 40-bit frame for transmit: on HF byte 0 0 (no preamp), byte 1 bit 0
 * (bypassed), byte 2 bit 7 set and bit 6 clear; from 25 MHz up also byte 4
 * bit 7 set and bit 6 clear (28.5 MHz: c0 38 4c a1 51 -> 00 39 8c a1 91,
 * stock in the emulator with UNLK high, 2026-12-15; without it 28 MHz gave
 * no RF on stock's FPGA); on V/UHF byte 4 bits 7 and 2 set, 6 and 1 clear
 * (4A -> 8C, 7A -> BC).
 *
 * On 145 and 433 MHz the emulator's stock firmware stopped after the
 * 40-bit frame: no SCTXS, no TX word; it waits there for something the
 * emulator does not give (open). Here the HF order is used for V/UHF too.
 *
 * The drive (DAC 1 channel 0) comes from radio_tx_power (percent) and the
 * radio's power table (below), or is radio_tx_drive when that is set by
 * hand. A transmission ends by itself after the seconds asked for. The
 * meters, read every poll while transmitting [SM]: FORL (AN2), REFL (AN3)
 * and IDL (AN1, the drain current: zeroing AN1 in the emulator zeroes
 * stock's ID meter, about 4.7 mA a count [VM]). AN7 is the battery.
 *
 * Where it stands (real radio, 438.5 MHz FM, stock's SHARC loaded, 5 W
 * dummy load, 2026-12-11): with the PA's bias from the calibration (below)
 * and drive 0x3F, FORL 174, REFL 111, IDL 113; stock at RF POWER 10 % (its
 * drive 0x47 there) showed ID 0.6 A and SWR under 1.2 on the same load, so the
 * PA works as stock's, and REFL's scale is not FORL's (the meters'
 * calibration is open). Without the bias the PA drew nothing. Our own
 * SHARC program (src/dsp/tx.c) gives the same: 1.15 W, ID 0.62 A at
 * 10 % in FM [HW]; in FM, AM, SSB and CW from the microphone, or a test
 * signal; the digital modes send nothing yet. */
int radio_tx_drive = -1;
int radio_tx_power = 10;
int radio_tx_level = 0x64;
volatile int radio_mic_gain = 50;
volatile int radio_comp_on, radio_comp_level = 5;
static int comp_sent = -1;              /* the 6A word last sent (comp_word); -1 none */

/* Our DSP's 6A word: COMP on (bit 8) and its level (dsp/tx.c) */
static void comp_word(void)
{
    int level = radio_comp_level < 0 ? 0 : radio_comp_level > 10 ? 10 : radio_comp_level;

    comp_sent = (radio_comp_on ? 0x100 : 0) | level;
    cmd(0x6A000000 | (uint32_t)comp_sent);
}

static int comp_now(void)
{
    int level = radio_comp_level < 0 ? 0 : radio_comp_level > 10 ? 10 : radio_comp_level;

    return (radio_comp_on ? 0x100 : 0) | level;
}

/* ---------------------------------------------------------- CW keying */

/* The KEY jack (service manual p18): tip = dot (and a straight key), ring
 * = dash, sleeve = common. Each side is a resistor ladder into the ARM's
 * ADC, shared with the external 4-key keypad: released 1023, the keypad's
 * levels 412..880, the paddle closed about 110 [HW, 2026-12-17]. Under
 * KEY_PRESSED is pressed.
 *
 * Our DSP times the elements (dsp/keyer.c): radio_key_poll() reads the
 * jack every 2 ms (the radio task's loop, app/main.c) and sends the paddle
 * when it changes (69 00 00 0p), and the settings when they change (68 0k
 * vvvv, below). Only in CW and with our DSP: elsewhere the keyer is off
 * (68 09 0000) and the jack is not looked at.
 *
 * BK-IN: the paddle pressed starts a transmission (tx_poll, as the PTT
 * does); the DSP holds the first element until the transmitter is up, and
 * says in its status words (subtype 2, radio_tx.key_hold) when it has
 * been idle for the BK-IN delay: then the transmission ends. With BK-IN
 * off the paddle only makes the side tone (practice; a test of the keyer
 * with nothing on the air), and keys the carrier while the PTT holds the
 * transmitter. */
#define KEY_PRESSED 300
#define KEY_WORDS 10

struct radio_keyer radio_key = { 0, 0, 0, 30, 4, 50, 0, 75, 20, 600 };
volatile int radio_key_paddle;
static int key_sent[KEY_WORDS], key_resend = 1;
static int paddle_sent = -1;
static int key_tx_want;                 /* BK-IN: a transmission asked for (tx_poll) */
static unsigned key_refusals;           /* refusals seen: none asked again till let go */

static int is_cw(int mode)
{
    return mode == RADIO_CW || mode == RADIO_CWR;
}

/* The 68 words that changed (all after a mode change: key_resend). k:
 * 0 KEY SPEED, 1 the key type, 2 Iambic B, 3 the dash ratio x 10, 4 the
 * rise time ms, 5 the side tone %, 6 the pitch Hz, 7 BK-IN, 8 its delay
 * x 10, 9 on (last, the others set first) */
static void key_words(int on)
{
    const struct radio_keyer *k = &radio_key;
    int v[KEY_WORDS] = { k->wpm, k->type, !k->iambic_a, k->ratio10, k->rise_ms, k->side, k->pitch,
                         k->bkin, k->delay10, on };

    for (int i = 0; i < KEY_WORDS; i++)
        if (key_resend || v[i] != key_sent[i]) {
            cmd(0x68000000 | (uint32_t)i << 16 | (uint32_t)(v[i] & 0xFFFF));
            if (i == 6 && radio.mode == RADIO_CW && !key_resend)
                cmd(0x11000000 | (uint32_t)(v[i] & 0xFFFF));      /* CW PITCH turned: the BFO too */
            key_sent[i] = v[i];
        }
    key_resend = 0;
}

/* Headphones in the [SP] jack: the sub-CPU's EXTSPK, bit 0 of its byte
 * 0x35, 1 with a plug in [HW, 2026-12-18]. Our DSP plays stereo on them
 * and the sum on the speaker without them: the 66 word (src/dsp/main.c),
 * with WFM's mono request in bit 1. Sent on a change, and after a mode
 * change with the keyer's words (key_resend). */
int radio_wfm_mono;
static int phones_sent = -1;

int radio_phones(void)
{
    return sublink_regs()[0x35] & 1;
}

static void phones_word(void)
{
    int v = radio_phones() | (radio_wfm_mono ? 2 : 0);

    if (key_resend || v != phones_sent) {
        phones_sent = v;
        cmd(0x66000000u | (uint32_t)v);
    }
}

void radio_key_poll(void)
{
    int on = dsp_from_sd && radio.rx && is_cw(radio.mode) && !radio_hold, p = 0;

    if (!dsp_from_sd || !radio.rx || radio_hold)
        return;                         /* no DSP of ours to tell */
    phones_word();                      /* before key_words() clears key_resend */
    key_words(on);
    if (on) {
        int dot = adc_read(4) < KEY_PRESSED, dash = adc_read(5) < KEY_PRESSED;

        if (radio_key.reverse && radio_key.type != 2) {
            int t = dot;

            dot = dash, dash = t;
        }
        p = dot | dash << 1;
    }
    if (p != paddle_sent) {
        cmd(0x69000000 | (uint32_t)p);
        paddle_sent = p;
    }
    radio_key_paddle = p;
    if (!p)
        key_refusals = radio_tx_refusals;
    if (on && radio_key.bkin && p && !radio_tx.on && key_refusals == radio_tx_refusals)
        key_tx_want = 1;
}

/* The 58 word: MIC GAIN in byte 0, 0..100 % as 0..255 (stock's rounding:
 * 30 % 4D, 50 % 80), radio_tx_level in byte 2. Stock sends it in FM, and
 * 58000000 after; ours (dsp_from_sd) takes its MIC GAIN in every mode, and
 * while receiving too. */
static void mic_word(void)
{
    int pct = radio_mic_gain < 0 ? 0 : radio_mic_gain > 100 ? 100 : radio_mic_gain;

    mic_sent = pct;
    cmd(0x58000000 | (uint32_t)radio_tx_level << 16 | (uint32_t)((pct * 255 + 50) / 100));
}
/* The PA's bias while transmitting [SM p76: PA-A unit, BIAS IC916]: DAC 2
 * channel 0 FIDV (the final, Q945) and channel 1 DIDV (the driver, Q931),
 * from IC131 D/A on the MCK/MDAT chain (DAC 2 is IC131: its channels 2,
 * 3, 4 are VUT1V, VUT2V, TRAFV). Stock's 0x2011B4AC writes them from
 * G+0x362/0x363 (G = 0x203E1B30) [FW]. With 0 there the final draws
 * nothing; on the user's radio at 433 MHz, drive 0, it began to draw at
 * FIDV 0xB0 and drew IDL +33 at 0xC0; DIDV alone did not move IDL (the
 * driver's current is not in it) [HW, 2026-12-11].
 *
 * Their values are the radio's own calibration (service manual 5-3, "FINAL
 * IDV", "DRIVER IDV"), in the EEPROM at 0x3FE24 (the IC705 chip's 0x1FF24):
 * five FIDV, then five DIDV, for HF, 50 MHz, 70 MHz, VHF and UHF. On the
 * user's radio "be be 00 be be ee ea 00 ee ea": the manual's DRIVER IDV
 * values (50 MHz and UHF EA, VHF EE) and 70 MHz skipped (00: not on this
 * model) [HW]. A band with no group, or 00 there, gets no bias: no PA.
 * radio_tx_fidv/didv, when 0..FF, are used instead (console "tx bias"). */
#define CAL_BIAS 0x3FE24
static uint8_t cal_fidv[5], cal_didv[5];

/* The power table, also the radio's calibration (service manual 5-4, "HF
 * Power MIN" ... "TUNE"): at 0x3FD5E, eight drive values (DAC 1 channel 0)
 * for each of the five groups above, for MIN, 1, 5, 10, 25, 50, 100 % and
 * TUNE. Stock's RAM holds it at 0x203EBDF5 [VM]; the place in the EEPROM
 * is where that RAM's neighbours (the bias, 0x3FE24) put it. On the
 * user's radio: HF 24 24 3a 4c 6e 92 c8 c8, 50 MHz 23 23 39 4b 6b 91 c7
 * c7, 70 MHz 00 00 1e 3f 66 93 d7 d7 (stock's default: not adjusted on
 * this model), VHF 1a 1a 2b 37 53 72 9f d7, UHF 23 23 38 47 66 89 bb d7
 * [HW]: 1 % equals MIN and TUNE 100 % on HF, as the manual's procedure
 * sets them. */
#define CAL_POWER 0x3FD5E
static uint8_t cal_power[5][8];

/* The Po meter's calibration, just before the power table: for each group
 * seven FORL readings (16 bits, little-endian) at 0, 0.1, 0.5, 1, 2.5, 5
 * and 10 W, the powers the manual's MIN ... 100 % steps are set to; the
 * first is written 0 by stock's adjustment code (0x20006924) [FW]. On the
 * user's radio UHF reads 0 24 117 196 360 547 818, and drive 0x47 (stock's
 * 10 %) gave FORL 213 [HW]. 70 MHz holds stock's default (not adjusted).
 * The struct these belong to is stock's 0x203EBD97 = the EEPROM's 0x3FD00
 * (its first 24 bytes: the S-meter's calibration, DSP.md). */
#define CAL_PO 0x3FD18
static uint16_t cal_po[5][7];

/* The SWR meter's calibration (the manual's "SWR2" adjustment, made with
 * a 2:1 dummy load): for each group four 16-bit words, little-endian,
 * stock's 0x203EBE3C (struct + 0xA5): FORL and REFL on 50 ohms, then FORL
 * and REFL on the 2:1 load [FW 0x200B5B94, 0x200B59BC]. On the user's
 * radio UHF holds 818 400 703 795 [HW]. */
#define CAL_SWR 0x3FDA5
static uint16_t cal_swr[5][4];

/* The ALC meter's calibration: per group two 16-bit words at 0x3FD87 +
 * 4 g, the sub-CPU's ALC reading (ALCL) at the bottom of the scale and at
 * its middle [FW 0x200B5AA4]; a third word per group (0x3FD9B + 2 g) only
 * stock's self-test reads. UHF: 141 and 936 [HW]. */
#define CAL_ALC 0x3FD87
static uint16_t cal_alc[5][2];
int radio_tx_fidv = -1, radio_tx_didv = -1;

static void tx_calibration(void)
{
    uint8_t b[10];

    if (eeprom_read(CAL_POWER, &cal_power[0][0], sizeof cal_power))
        memset(cal_power, 0, sizeof cal_power);     /* drive 0 */
    {
        uint8_t po[70];

        if (eeprom_read(CAL_PO, po, sizeof po) == 0)
            for (int i = 0; i < 35; i++)
                cal_po[i / 7][i % 7] = (uint16_t)(po[2 * i] | po[2 * i + 1] << 8);
    }
    {
        uint8_t w[40];

        if (eeprom_read(CAL_SWR, w, sizeof w) == 0)
            for (int i = 0; i < 20; i++)
                cal_swr[i / 4][i % 4] = (uint16_t)(w[2 * i] | w[2 * i + 1] << 8);
        if (eeprom_read(CAL_ALC, w, 20) == 0)
            for (int i = 0; i < 10; i++)
                cal_alc[i / 2][i % 2] = (uint16_t)(w[2 * i] | w[2 * i + 1] << 8);
    }
    if (eeprom_read(CAL_BIAS, b, sizeof b)) {
        LOGW("PA bias: the EEPROM did not answer; no bias, no PA");
        return;
    }
    memcpy(cal_fidv, b, 5);
    memcpy(cal_didv, b + 5, 5);
    LOGI("PA bias (HF 50 70 VHF UHF): final %02x %02x %02x %02x %02x, driver %02x %02x %02x %02x %02x",
         b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9]);
}

/* the calibration group of @band: 0 HF, 1 50 MHz, 2 70 MHz, 3 VHF, 4 UHF;
 * -1 for the bands between them */
static int bias_group(int band)
{
    if (band <= 18)
        return 0;
    if (band == 23 || band == 24)
        return band - 22;
    if (band == 26 || band == 27)
        return 3;
    return band == 28 ? 4 : -1;
}

/* The drive for @band at @pct percent: the power table's points, MIN for
 * 0 %, straight lines between them; radio_tx_drive instead when set */
static uint8_t tx_drive_of(int band, int pct)
{
    static const uint8_t at[7] = { 0, 1, 5, 10, 25, 50, 100 };
    int g = bias_group(band), i;
    const uint8_t *p;

    if (radio_tx_drive >= 0)
        return (uint8_t)radio_tx_drive;
    if (g < 0)
        return 0;
    p = cal_power[g];
    if (pct <= 0)
        return p[0];
    if (pct >= 100)
        return p[6];
    for (i = 1; pct > at[i + 1]; i++)
        ;
    return (uint8_t)(p[i] + (p[i + 1] - p[i]) * (pct - at[i]) / (at[i + 1] - at[i]));
}

/* The ALC: SSB's and AM's peak in the transmit IF (our DSP's 6F word,
 * dsp/tx.c). Below the radio's ALC the RF follows the IF linearly, and
 * how much RF a level gives depends on the band far more than on RF
 * POWER, which only sets where the ALC holds it [HW, 2026-12-18, into a
 * dummy load at 10 %: an IF of 1024 / 32768 gave the same 0.34 W at 14.2
 * MHz at 10, 50 and 100 %; held at 1.2 .. 1.5 W at 10 %, 5.1 .. 5.5 W at
 * 50 %]. tx_p31 is that RF, mW at 1024, per band record, measured on the
 * user's radio at one frequency each (*) and the neighbours' between.
 * The peak for RF POWER P is then 1024 sqrt(P / p31), times ALC_INTO
 * (about 1.6 dB) so that speech's peaks just enter the ALC: its meter
 * moves a little, as stock's, and the radio's own loop sets the last dB. */
static const uint16_t tx_p31[29] = {
    400, 400 /* 1.9 */, 400, 550 /* 3.6 */, 450, 450, 400 /* 7.1 */,
    400, 440 /* 10.12 */, 400, 340 /* 14.2 */, 340, 240 /* 18.1 */, 150,
    100 /* 21.2 */, 100, 50 /* 24.9 */, 50, 390 /* 28.5 */, 300, 300,
    300, 300, 240 /* 50.2 */, 240, 120, 120, 120 /* 145 */, 110 /* 433.5 */,
};
#define ALC_INTO_X100 120

/* a square root, rounded down */
static uint32_t isqrt(uint64_t v)
{
    uint64_t r = 0, b = (uint64_t)1 << 62;

    while (b > v)
        b >>= 2;
    while (b) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
        b >>= 2;
    }
    return (uint32_t)r;
}

/* the peak, of 32768, for @band at @pct (RF POWER: 100 mW a percent, the
 * power table's points); within 256 .. 16384 */
static int alc_level(int band, int pct)
{
    uint64_t mw = (uint64_t)(pct < 1 ? 1 : pct) * 100;
    int p31 = band >= 0 && band < 29 ? tx_p31[band] : 300;
    uint32_t l = isqrt(mw * 1024 * 1024 * ALC_INTO_X100 * ALC_INTO_X100 / (10000 * (uint64_t)p31));

    return l < 256 ? 256 : l > 16384 ? 16384 : (int)l;
}

static int alc_sent = -1;               /* the 6F word's last level; -1 none */

static void alc_word(void)
{
    alc_sent = alc_level(radio.band, radio_tx_power);
    cmd(0x6F000000 | (uint32_t)alc_sent);
}

/* Po in mW from a FORL reading on @band: the Po table's points, straight
 * lines between them; -1 with no table */
int radio_tx_po_mw(int band, int forl)
{
    static const int mw[7] = { 0, 100, 500, 1000, 2500, 5000, 10000 };
    int g = bias_group(band), i;
    const uint16_t *t;

    if (g < 0 || cal_po[g][6] == 0)
        return -1;
    t = cal_po[g];
    if (forl <= 0)
        return 0;
    for (i = 0; i < 5 && forl > t[i + 1]; i++)
        ;
    if (t[i + 1] == t[i])
        return mw[i];
    return mw[i] + (mw[i + 1] - mw[i]) * (forl - t[i]) / (t[i + 1] - t[i]);
}

/* The reflection coefficient |G| x 1023 from FORL and REFL, as stock's
 * SWR meter works it out [FW 0x200B59BC]: REFL less what a 50-ohm load
 * gives at this FORL (the detector's directivity), as a share of FORL,
 * scaled so the 2:1 calibration point comes out at 1/3 (341). Stock's
 * steps, integer for integer: K = 85 p2 / (p3 - p1 p2 / p0), then
 * (REFL - FORL p1 / p0) K / 4, against 64 FORL. 0 below FORL 20 or under
 * the 50-ohm line; -1 with no calibration. */
int radio_tx_gamma(int band, int forl, int refl)
{
    int g = bias_group(band);
    const uint16_t *p;
    int t, k, d;

    if (g < 0 || !cal_swr[g][0] || !cal_swr[g][2])
        return -1;
    p = cal_swr[g];
    if (p[3] <= p[1] * p[2] / p[0])
        return -1;
    k = 85 * p[2] / (p[3] - p[1] * p[2] / p[0]);
    if (forl <= 20)
        return 0;
    t = forl * p[1] / p[0];
    if (refl <= t)
        return 0;
    d = (refl - t) * k;
    if (d >= 0x40000)
        return 1023;
    d >>= 2;
    if (d > forl * 64)
        return 1023;
    return d * 1023 / (forl * 64);
}

/* SWR x 10 from |G| x 1023; 999 for a total reflection */
int radio_tx_swr_x10(int gamma)
{
    if (gamma < 0)
        return -1;
    if (gamma >= 1000)
        return 999;
    return (10 * (1023 + gamma) + (1023 - gamma) / 2) / (1023 - gamma);
}

/* The ALC meter, 0..100 % of its scale, from the sub-CPU's ALCL reading:
 * stock puts the calibration's two points at 0 and half the scale
 * [FW 0x200B5AA4, the interpolation at 0x20126FBC]; -1 with no reading or
 * calibration. Stock raises both points by a fifth in one case it tests
 * (a setting not yet known); not done here. */
int radio_tx_alc_pct(int band, int alcl)
{
    int g = bias_group(band);
    const uint16_t *a;
    int pct;

    if (g < 0 || alcl < 0 || cal_alc[g][1] <= cal_alc[g][0])
        return -1;
    a = cal_alc[g];
    if (alcl <= a[0])
        return 0;
    pct = (alcl - a[0]) * 50 / (a[1] - a[0]);
    return pct > 100 ? 100 : pct;
}

/* the drain current in mA from an IDL reading: stock showed ID 0.6 A
 * where IDL read 121 (UHF, its 10 %, 2026-12-11) [HW]; no offset known */
int radio_tx_id_ma(int idl)
{
    return idl * 600 / 121;
}

/* the supply in mV: AN7 reads BTVIN, the battery through a divider to
 * 0.359 of it (service manual), on a 3.3 V, 10-bit scale. Read about once
 * a second while receiving, at each meter reading while transmitting. */
volatile int radio_vd_mv = -1;

static void read_vd(void)
{
    radio_vd_mv = (int)adc_read(7) * 9189 / 1000;  /* 3300 / 1023 / 0.359 = 9.189 mV a count */
}

/* the PA's bias for @band: *f final, *d driver */
static void tx_bias_of(int band, uint8_t *f, uint8_t *d)
{
    int g = bias_group(band);

    *f = g < 0 ? 0 : cal_fidv[g];
    *d = g < 0 ? 0 : cal_didv[g];
    if (radio_tx_fidv >= 0)
        *f = (uint8_t)radio_tx_fidv;
    if (radio_tx_didv >= 0)
        *d = (uint8_t)radio_tx_didv;
}
volatile int radio_want_tx = -1;        /* seconds to transmit, 0 stop; -1 nothing asked */
volatile int radio_ft8_on;
static volatile int radio_want_ft8 = -1;

void radio_ft8_usb_enable(int on)
{
    int v = on ? 1 : 0;
    radio_ft8_on = v;
    radio_want_ft8 = v;
}
volatile int radio_tx_hold, radio_tx_end, radio_tx_finished;
volatile int radio_tx_waking;
const struct radio_dmr_repeater_ops *radio_dmr_rep;       /* radio.h: a digital mode's terminator */
#define TX_TAIL_MAX_MS 800              /* its time at most (P25: up to two LDUs, 360 ms, and a TDU) */
volatile int radio_want_dsp_flash;      /* 1: boot the SHARC from its flash (stock's program) */
volatile int radio_hold, radio_held;    /* radio.h: the DSP link left alone */
struct radio_tx_state radio_tx;

#define P5_TRAS   (1u << 0)
#define P4_SCTXS  (1u << 9)
#define P3_RXS_ALL 0xE000u

static void pin_set(int port, uint16_t bits, int level)
{
    REG32(0xFCFE3100 + 4 * port) = (uint32_t)bits << 16 | (level ? bits : 0);
}

static uint32_t rx_func_byte(void)
{
    return modes[radio.mode].dem;       /* bits 15..8 of the 00 word */
}

static uint32_t group_of(int mode, int band)
{
    uint32_t group = modes[mode].group;

    if (band >= 17 && mode != RADIO_WFM)
        group &= 3;                     /* as mode_words() */
    return group;
}

/* DAC 1 channel 1 while transmitting: 61 on HF and 70 MHz, 76 on 50 MHz
 * (stock, 50.1 / 70.2 MHz) [VM], 6C VHF, 6A UHF */
static uint8_t tx_bias(int band)
{
    return band == 23 ? 0x76 : band <= HF_TOP_BAND ? 0x61 : band == 28 ? 0x6A : 0x6C;
}

static int tx_shifted;                  /* 1 if TX frequency differed from RX frequency */

static void tx_on(void)
{
    uint32_t thz = radio_tx_hz(), rhz = radio_rx_hz(radio.hz);
    int band = band_of(thz), fm = radio.mode == RADIO_FM;
    uint32_t dd = rx_func_byte() << 8;
    uint8_t f40[5];

    tx_shifted = thz != rhz;
    radio_tx.tx_hz = thz;
    radio_tx.tx_band = band;
    if (tx_shifted) {
        if (band != radio.band)
            front_end(band, thz);
        cmd(0x13000000 | (thz / 100 & 0xFFFFFF));
        sub_hz = thz;
    }
    memcpy(f40, rx_f40, sizeof f40);
    if (band <= HF_TOP_BAND) {
        f40[0] = 0;
        f40[1] |= 1;
        f40[2] = (uint8_t)((f40[2] & ~0x40) | 0x80);
        if (band >= 17)                 /* 25..74.8 MHz: the mixing path to TX */
            f40[4] = (uint8_t)((f40[4] & ~0x40) | 0x80);
    } else {
        f40[4] = (uint8_t)((f40[4] & ~0x42) | 0x84);
    }
    radio_tx.p3 = P(3) & P3_RXS_ALL;
    cmd(audio_word(0));                 /* the receive audio gated */
    radio.squelch_open = 0;
    cmd(0x020011A0 | group_of(radio.mode, band));
    delay_ms(35);
    pin_set(5, P5_TRAS, 1);
    delay_ms(4);
    pin_set(3, P3_RXS_ALL, 0);
    cmd(0x00000002 | dd);
    cmd(0x45800000);
    sub_tx = 1;                         /* the sub-CPU: transmit (radio_sub_apply) */
    rf_frame(RF_FRAME40, f40);
    if (band > HF_TOP_BAND) {
        static const uint8_t f24[3] = { 0x40, 0, 0 };

        rf_frame(RF_FRAME24, f24);
        rf_dac(RF_DAC2, 2, 0xFF);
        rf_dac(RF_DAC2, 3, 0xFF);
    }
    if (fm || dsp_from_sd)
        mic_word();
    if (dsp_from_sd) {
        alc_word();                     /* SSB's and AM's peak (the ALC) */
        comp_word();                    /* and COMP */
    }
    radio_tx.drive = tx_drive_of(band, radio_tx_power);
    rf_dac(RF_DAC1, 0, radio_tx.drive);
    for (uint32_t t0 = ticks(); (sub_tx_sent != 1 || sub_sent != thz) && ticks() - t0 < 120 * TICKS_PER_MS;)
        ;                               /* the gui task's turn (it runs above us) */
    if (sub_tx_sent != 1 || sub_sent != thz)
        LOGW("TX: the sub-CPU was not told");
    pin_set(4, P4_SCTXS, 1);
    delay_ms(2);
    cmd(0x00800002 | dd);
    if (band <= HF_TOP_BAND) {
        relay_frame(rx_f24, 0x0200, 5);
        cmd(0x00800412 | dd);
        delay_ms(5);
        relay_frame(rx_f24, 0, 0);
    } else {
        delay_ms(5);
        cmd(0x00800412 | dd);
    }
    delay_ms(5);
    rf_dac(RF_DAC1, 1, tx_bias(band));
    tx_bias_of(band, &radio_tx.fidv, &radio_tx.didv);
    rf_dac(RF_DAC2, 0, radio_tx.fidv);  /* the PA's bias, last */
    rf_dac(RF_DAC2, 1, radio_tx.didv);
}

static void tx_off(void)
{
    int band = radio_tx.tx_band >= 0 ? radio_tx.tx_band : radio.band, fm = radio.mode == RADIO_FM;
    uint32_t dd = rx_func_byte() << 8;
    uint8_t f40[5];

    rf_dac(RF_DAC2, 0, 0);              /* the PA's bias off first */
    rf_dac(RF_DAC2, 1, 0);
    pin_set(5, P5_TRAS, 0);
    sub_tx = 0;
    delay_ms(2);
    cmd(0x00800002 | dd);
    cmd(0x020001A0 | group_of(radio.mode, radio.band));
    delay_ms(5);
    pin_set(4, P4_SCTXS, 0);
    delay_ms(2);
    cmd(0x00000006 | dd);
    cmd(0x45800000);
    if (fm && !dsp_from_sd)
        cmd(0x58000000);                /* stock's; ours keeps its MIC GAIN (mic_word) */
    if (tx_shifted) {
        uint32_t rhz = radio_rx_hz(radio.hz);

        if (band != radio.band)
            front_end(radio.band, rhz);
        cmd(0x13000000 | (rhz / 100 & 0xFFFFFF));
        sub_hz = rhz;
        tx_shifted = 0;
    }
    memcpy(f40, rx_f40, sizeof f40);
    if (radio.band <= HF_TOP_BAND) {
        f40[0] = 0;
        f40[1] |= 1;                    /* the preamp still bypassed */
    }
    rf_frame(RF_FRAME40, f40);
    if (radio.band <= HF_TOP_BAND)
        relay_frame(rx_f24, 0x0100, 11);
    rf_frame(RF_FRAME24, rx_f24);
    pin_set(3, P3_RXS_ALL, 0);
    pin_set(3, (uint16_t)radio_tx.p3, 1);
    cmd(audio_word(0) | 1);
    cmd(func_word(radio.mode));
    rf_frame(RF_FRAME40, rx_f40);
    rf_dac(RF_DAC1, 1, 0);
    rf_dac(RF_DAC2, 2, rx_dac2[0]);
    rf_dac(RF_DAC2, 3, rx_dac2[1]);
    cmd(audio_word(0));
}

/* the meters while transmitting: the last and the highest */
static void tx_meters(void)
{
    static const int ch[3] = { 2, 3, 1 };      /* FORL, REFL, IDL */

    for (int i = 0; i < 3; i++) {
        int v = (int)adc_read(ch[i]);

        radio_tx.now[i] = v;
        if (v > radio_tx.max[i])
            radio_tx.max[i] = v;
    }
    for (int i = 0; i < 8; i++)
        radio_tx.an_tx[i] = (uint16_t)adc_read(i);
    read_vd();
    {   /* the sub-CPU's ALCL, 7 + 7 bits (radio_sub_apply asks for it) */
        const uint8_t *r = sublink_regs();
        int v = (r[0x27] & 0x7F) << 7 | (r[0x28] & 0x7F);

        radio_tx.alcl = v;
        if (v > radio_tx.alcl_max)
            radio_tx.alcl_max = v;
        if (v < radio_tx.alcl_min)
            radio_tx.alcl_min = v;
    }
}

/* The microphone's PTT: P5_5 (MICPTT), high while pressed [SM p85, VM;
 * low at rest on the user's radio, HW]. Taken as pressed or released
 * once it reads the same for PTT_DEBOUNCE_MS; a transmission by PTT lasts
 * while it is held, PTT_MAX_S at most (the time-out timer). */
#define P5_MICPTT       (1u << 5)
#define PTT_DEBOUNCE_MS 20
#define PTT_MAX_S       180

static int ptt_poll(uint32_t now)
{
    static int level, stable;
    static uint32_t since;
    int v = (PPR(5) & P5_MICPTT) != 0 || bt_ptt();     /* or a Bluetooth headset's */

    if (v != level) {
        level = v;
        since = now;
    } else if (v != stable && now - since >= PTT_DEBOUNCE_MS * TICKS_PER_MS) {
        stable = v;
        return v ? 1 : 0;               /* an edge: pressed, released */
    }
    return -1;
}

/* What the mode would send that is not set (app/menu_ui.c, SET > My
 * Station: "MY CALL", "DMR ID" ...), 0 if nothing; 0 as a pointer: no
 * check (BOOT.BIN). A transmission asked for then is not started. */
const char *(*radio_tx_check)(int mode);
volatile const char *radio_tx_refused;  /* the last thing missing */
volatile unsigned radio_tx_refusals;    /* times a transmission was refused */
volatile int radio_tx_refused_band;     /* 1: refused for the frequency, radio_tx_refused says why */

/* 1 if this radio has a transmit path at @hz. From 200 to 400 MHz it has
 * none: the VHF transmit chain has a fixed 144..148 MHz band-pass before
 * the PA (service manual p76) and UHF's is 430..450 MHz, neither switched
 * by us. On 222 MHz (FM, 10 %, dummy load) the carrier came out about 38
 * dB under 145.5 MHz's with a spur 540 kHz off only 6 dB under it, and the
 * PA drew 0.28 A against 0.86 A: no drive reaches it [HW, 2026-12-15].
 * Receiving there is fine. */
#define TX_BATTERY_MIN_PCT 2            /* 3.4 V a cell: at it and under, no transmitting */

static int tx_path_at(uint32_t hz)
{
    return hz < 200000000u || hz >= 400000000u;
}

static int battery_empty(void)
{
    int pct = charger_percent();

    return pct >= 0 && pct <= TX_BATTERY_MIN_PCT && charger_power() != CHARGER_ON_DC;
}

int radio_tx_possible(void)
{
    return radio.rx && tx_path_at(radio.hz) && !battery_empty() &&
           !(radio_tx_check && radio_tx_check(radio.mode));
}

/* The PA's protection, ours (stock's ARM does its own; we found no
 * circuit that does it for us): every poll while transmitting (10 ms),
 * from the meters tx_meters just read.
 *
 * - The reflected power: over PROTECT_REFL_MW the drive steps down an
 *   eighth a poll (over PROTECT_HARD_MW it is halved: from 10 W into an
 *   open or a short down to about 1 W in a few polls, not 10 to 20),
 *   and back up a step a poll once under
 *   PROTECT_BACK_MW, to what RF POWER asks. A high SWR alone never ends
 *   a transmission: an antenna tuner needs a carrier into the mismatch
 *   to tune, and gets it, folded back to about 1 W; tuned, the power
 *   comes back by itself.
 * - The PA's current (IDL): over PROTECT_FOLD_MA the drive steps down the
 *   same way; over PROTECT_TRIP_MA for PROTECT_POLLS polls running the
 *   transmission ends (radio_tx_tripped says so).
 * The limits are ours, not stock's (not known yet). Without the SWR or
 * Po calibration in the EEPROM, |G| over SWR 2.5 folds back instead. */
#define PROTECT_REFL_MW  1000           /* reflected power: fold back over this */
#define PROTECT_HARD_MW  2000           /* ... over this, the drive halved at once */
#define PROTECT_BACK_MW  700            /* ... and back up under this */
#define PROTECT_FOLD_G   438            /* no Po table: |G| x 1023 at SWR 2.5 */
#define PROTECT_BACK_G   341            /* ... and SWR 2.0 */
#define PROTECT_FOLD_MA  2600
#define PROTECT_TRIP_MA  3200
#define PROTECT_POLLS    3

volatile const char *radio_tx_tripped;  /* "PA 3.5 A": the last stop */
volatile int radio_tx_fold;             /* RADIO_FOLD_*: the power held under RF POWER's, and why */
volatile int radio_tx_fold_swr;         /* ... the SWR x 10 then (-1 none) */
volatile int radio_tx_fold_ma;          /* ... and the PA's current */
volatile int radio_tx_swr = -1;         /* the SWR x 10 at the last poll, -1 none (too little power, no calibration) */
volatile unsigned radio_tx_trips;       /* stops, for the screen's note */
static char tripped[24];

/* 1: stop now (radio_tx_tripped says why) */
static int tx_protect(void)
{
    static int ma_over, folding;
    int band = radio_tx.tx_band >= 0 ? radio_tx.tx_band : radio.band;
    int g = radio_tx_gamma(band, radio_tx.now[0], radio_tx.now[1]);
    int ma = radio_tx_id_ma(radio_tx.now[2]), po = radio_tx_po_mw(band, radio_tx.now[0]);
    int target = tx_drive_of(band, radio_tx_power), d = radio_tx.drive, high, low, hard = 0;

    if (radio_tx.ms_on == 0)            /* a new transmission */
        ma_over = folding = 0;
    radio_tx.ms_on++;
    ma_over = ma >= PROTECT_TRIP_MA ? ma_over + 1 : 0;
    if (ma_over >= PROTECT_POLLS) {
        format(tripped, sizeof tripped, "PA %d.%d A", ma / 1000, ma % 1000 / 100);
        radio_tx_tripped = tripped;
        radio_tx_trips++;
        LOGW("TX stopped: %s (FORL %d REFL %d IDL %d, drive %02x)", tripped, radio_tx.now[0],
             radio_tx.now[1], radio_tx.now[2], d);
        return 1;
    }
    if (g < 0) {                        /* no SWR calibration: the current alone */
        high = 0, low = 1;
    } else if (po >= 0) {               /* the reflected power, mW: Po |G|^2 */
        int refl = (int)((int64_t)po * g * g / (1023 * 1023));

        high = refl > PROTECT_REFL_MW, low = refl < PROTECT_BACK_MW;
        hard = refl > PROTECT_HARD_MW;
    } else {
        high = g >= PROTECT_FOLD_G, low = g < PROTECT_BACK_G;
    }
    if (hard || high || ma >= PROTECT_FOLD_MA)      /* why, for the screen */
        radio_tx_fold = hard || high ? RADIO_FOLD_SWR : RADIO_FOLD_CURRENT;
    radio_tx_fold_swr = radio_tx_swr_x10(g);
    radio_tx_fold_ma = ma;
    radio_tx_swr = radio_tx.now[0] > 20 ? radio_tx_fold_swr : -1;
    if (hard)
        d /= 2;                         /* far over: halved */
    else if (high || ma >= PROTECT_FOLD_MA)
        d -= d / 8 > 0 ? d / 8 : 1;     /* fold back */
    else if (low && d < target)
        d++;                            /* and back */
    if (d > target)
        d = target;                     /* RF POWER turned down meanwhile */
    if (d < 0)
        d = 0;
    if (d != radio_tx.drive) {
        if (d < radio_tx.drive && !folding)
            LOGW("TX: folding back (SWR %d/10, Po %d mW, %d mA)", radio_tx_swr_x10(g), po, ma);
        folding = d < target;
        radio_tx.drive = (uint8_t)d;
        rf_dac(RF_DAC1, 0, radio_tx.drive);
    }
    if (d >= target)
        radio_tx_fold = RADIO_FOLD_NONE;        /* all of RF POWER's again */
    return 0;
}

/* radio_poll()'s part: 1 while transmitting (the rest waits) */
static int tx_poll(void)
{
    int want = radio_want_tx;
    uint32_t now = ticks();
    int ptt = ptt_poll(now), stop;
    static int by_ptt, by_key;
    /* DMR repeater state machine (OpenDMR RMO + DM32-nxdn-p25 PTT safety):
     *   0 = idle, 1 = sending 1x CSBK 0x38 wake-up, 2 = listening for >=4 BS bursts + CC match,
     *   3 = precision waiting for TS1/TS2 slot edge before keying synchronized TDMA voice */
    static int rep_st, rep_tries;
    static uint32_t rep_t0, rep_target, ptt_rel_t0;
    static int ptt_rel_armed;
    static char rep_err[32];

    if (radio_net_tx_hook || radio_rf_isolated) {
        rep_st = 0;
        rep_tries = 0;
        radio_tx_waking = 0;
        ptt_rel_armed = 0;
        if (radio_net_tx_hook) {
            if (ptt == 1) {
                ptt_src = (PPR(5) & P5_MICPTT) ? 0 : 2;
                bt_audio_words();
                radio_net_tx_hook(1);
            } else if (ptt == 0) {
                ptt_src = -1;
                radio_net_tx_hook(0);
            }
        }
        key_tx_want = 0;
        if (radio_tx.on) {              /* safety: never leave RF PA keyed in MMDVM mode */
            tx_off();
            radio_tx.on = 0;
        }
        return 0;
    }

    if (ptt == 1 && want < 0 && !radio_tx.on && rep_st == 0) {
        by_ptt = 1;
        ptt_rel_armed = 0;
        ptt_src = (PPR(5) & P5_MICPTT) ? 0 : 2; /* whose PTT: whose audio */
        bt_audio_words();
        if (radio.mode == RADIO_DMR && radio.dup != RADIO_DUP_OFF && radio_dmr_rep) {
            if (radio_dmr_rep->downlink_ok(400, 4)) {
                uint32_t wt = radio_dmr_rep->slot_wait_ticks();

                radio_dmr_rep->set_mode(1);
                rep_target = now + wt;
                rep_st = 3;
                LOGI("PTT pressed (DMR repeater synced CC %d, align %lu ms)",
                     radio_dmr_rep->bs_cc(), (unsigned long)(wt / TICKS_PER_MS));
            } else {
                rep_tries = 1;
                radio_dmr_rep->set_mode(2);     /* 1x ETSI CSBK 0x38 wake-up */
                rep_st = 1;
                radio_tx_waking = 1;
                want = 2;                       /* short safety cap for wake-up burst */
                LOGI("PTT pressed (DMR repeater CSBK 0x38 wake-up 1/3)");
            }
        } else {
            if (radio_dmr_rep)
                radio_dmr_rep->set_mode(0);
            want = PTT_MAX_S;
            LOGI("PTT pressed");
        }
    } else if (key_tx_want && want < 0 && !radio_tx.on && !by_ptt) {
        want = PTT_MAX_S;               /* BK-IN: the paddle (radio_key_poll) */
        by_key = 1;
        key_tx_want = 0;
    } else if (ptt == 0 && by_ptt) {
        want = 0;
        by_ptt = 0;
        ptt_src = -1;
        ptt_rel_armed = 1;
        ptt_rel_t0 = now;
        if (rep_st != 0) {
            rep_st = 0;
            rep_tries = 0;
            radio_tx_waking = 0;
            if (radio_dmr_rep)
                radio_dmr_rep->set_mode(0);
        }
        LOGI("PTT released");
    }

    /* DMR repeater wake-up -> 4x BS burst + CC check -> precision TS1/TS2 slot-aligned TX */
    if (rep_st == 2 && !radio_tx.on) {
        if (!by_ptt || radio.mode != RADIO_DMR || !radio_dmr_rep) {
            rep_st = 0;
            rep_tries = 0;
            radio_tx_waking = 0;
        } else if (radio_dmr_rep->downlink_ok(150, 4)) {
            uint32_t wt = radio_dmr_rep->slot_wait_ticks();

            LOGI("DMR repeater awake (4x BS locked in %lu ms, CC %d, align %lu ms)",
                 (unsigned long)((now - rep_t0) / TICKS_PER_MS),
                 radio_dmr_rep->bs_cc(), (unsigned long)(wt / TICKS_PER_MS));
            radio_dmr_rep->set_mode(1);
            rep_target = now + wt;
            rep_st = 3;
        } else if (now - rep_t0 >= 600u * TICKS_PER_MS) {
            int bcc = radio_dmr_rep->bs_cc(), tcc = radio_dmr_rep->tx_cc();

            if (bcc >= 0 && bcc != tcc) {
                format(rep_err, sizeof rep_err, "Relais DMR: CC %d != %d", bcc, tcc);
                radio_tx_refused = rep_err;
                radio_tx_refused_band = 1;
                radio_tx_refusals++;
                LOGW("DMR repeater CC mismatch: BS CC %d != TX CC %d", bcc, tcc);
                radio_dmr_rep->set_mode(0);
                rep_st = 0;
                rep_tries = 0;
                radio_tx_waking = 0;
            } else if (rep_tries < 3) {
                rep_tries++;
                radio_dmr_rep->set_mode(2);
                rep_st = 1;
                want = 2;
                LOGI("DMR repeater wake-up retry %d/3", rep_tries);
            } else {
                radio_tx_refused = "Relais DMR sans reponse";
                radio_tx_refused_band = 1;
                radio_tx_refusals++;
                LOGW("DMR repeater did not answer after 3 wake-up tries");
                radio_dmr_rep->set_mode(0);
                rep_st = 0;
                rep_tries = 0;
                radio_tx_waking = 0;
            }
        }
    }
    if (rep_st == 3 && !radio_tx.on) {
        if (!by_ptt || radio.mode != RADIO_DMR || !radio_dmr_rep) {
            rep_st = 0;
            rep_tries = 0;
            radio_tx_waking = 0;
        } else {
            int32_t rem = (int32_t)(rep_target - ticks());

            if (rem <= 12 * (int32_t)TICKS_PER_MS) {
                /* Precision spin-wait (<12 ms) eliminates 10 ms radio_poll() jitter */
                while ((int32_t)(rep_target - ticks()) > 0)
                    ;
                now = ticks();
                rep_st = 0;
                rep_tries = 0;
                radio_tx_waking = 0;
                want = PTT_MAX_S;
            }
        }
    }

    if (radio_want_dsp_flash && !radio_tx.on) {
        radio_want_dsp_flash = 0;
        if (dsp_reload(0) == DSP_OK)
            radio_restart(radio.hz, radio.mode);
    }
    if (want >= 0) {
        radio_want_tx = -1;
        const char *missing = want > 0 && radio_tx_check ? radio_tx_check(radio.mode) : 0;

        /* the battery nearly empty and no DC: the PA's supply is the
         * battery (USB only charges it), and gives no power [HW,
         * 2026-12-18: 6.4 V, 0.02 W out at 10 %] */
        if (want > 0 && !radio_tx.on && battery_empty()) {
            radio_tx_refused = "TX: BATTERY EMPTY";
            radio_tx_refused_band = 1;
            radio_tx_refusals++;
            LOGW("TX refused: the battery at %d mV, no DC", charger.vbat_mv);
        } else if (want > 0 && !radio_tx.on &&
                   (radio.mode == RADIO_TETRA || radio.mode == RADIO_POCSAG ||
                    radio.mode == RADIO_ACARS || radio.mode == RADIO_VDL2)) {
            radio_tx_refused = radio.mode == RADIO_TETRA  ? "TETRA: receive only"
                             : radio.mode == RADIO_POCSAG ? "POCSAG: receive only"
                             : radio.mode == RADIO_ACARS  ? "ACARS: receive only"
                             : "VDL2: receive only";
            radio_tx_refused_band = 1;
            radio_tx_refusals++;
            LOGW("TX refused: %s", radio_tx_refused);
        } else if (want > 0 && !radio_tx.on && (!radio_can_tune(radio_tx_hz()) || !tx_path_at(radio_tx_hz()))) {
            radio_tx_refused = "TX FREQ: receive only";
            radio_tx_refused_band = 1;
            radio_tx_refusals++;
            LOGW("TX refused: no transmit path at %lu.%06lu MHz", (unsigned long)(radio_tx_hz() / 1000000),
                 (unsigned long)(radio_tx_hz() % 1000000));
        } else if (missing && !radio_tx.on) {  /* who we are not set: no transmission */
            radio_tx_refused = missing;
            radio_tx_refused_band = 0;
            radio_tx_refusals++;
            LOGW("TX refused: no %s (SET > My Station)", missing);
        } else if (want > 0 && !radio_tx.on && radio.rx) {
            if (want > 30 && !by_ptt)
                want = 30;
            for (int i = 0; i < 3; i++)
                radio_tx.max[i] = 0;
            radio_tx.alcl_max = 0, radio_tx.alcl_min = 0x3FFF;
            radio_tx.comp_db10 = -1;
            radio_tx.key_hold = -1;
            for (int i = 0; i < 3; i++)
                radio_tx.idle[i] = (int)adc_read(i == 2 ? 1 : 2 + i);
            for (int i = 0; i < 8; i++)
                radio_tx.an_rx[i] = (uint16_t)adc_read(i);
            memcpy(radio_tx.sub_rx, sublink_regs() + 0x20, sizeof radio_tx.sub_rx);
            LOGI("TX on: %lu.%06lu MHz (RX %lu.%06lu), mode %d, drive %02x, %d s",
                 (unsigned long)(radio_tx_hz() / 1000000), (unsigned long)(radio_tx_hz() % 1000000),
                 (unsigned long)(radio.hz / 1000000), (unsigned long)(radio.hz % 1000000),
                 radio.mode, tx_drive_of(band_of(radio_tx_hz()), radio_tx_power), want);
            radio_tx_finished = 0;
            tx_on();
            radio_tx.ms_on = 0;         /* tx_protect: a new one */
            radio_tx.on = 1;
            radio_tx.t0 = now;
            radio_tx.until = now + (uint32_t)want * 1000u * TICKS_PER_MS;
        } else if (want == 0 && radio_tx.on) {
            radio_tx.until = now;
        }
        if (want > 0 && !radio_tx.on) {
            rep_st = 0;
            rep_tries = 0;
            radio_tx_waking = 0;
        }
    }
    if (!radio_tx.on) {
        static uint32_t vd_at;

        by_key = 0;                     /* refused, or over */
        if (now - vd_at >= 1000u * TICKS_PER_MS) {
            vd_at = now;
            read_vd();
        }
        return 0;
    }
    tx_meters();
    stop = tx_protect();                /* the PA in danger: off now, no terminator */
    if (radio_mic_gain != mic_sent && (radio.mode == RADIO_FM || dsp_from_sd))
        mic_word();                     /* MIC GAIN turned while transmitting */
    if (dsp_from_sd && alc_level(radio.band, radio_tx_power) != alc_sent)
        alc_word();                     /* RF POWER turned meanwhile */
    if (dsp_from_sd && comp_now() != comp_sent)
        comp_word();                    /* COMP switched or turned meanwhile */
    if (radio_status_on)
        status_words();                 /* what the DSP says meanwhile (radio_words) */
    if (ptt_rel_armed && (now - ptt_rel_t0) >= 1500u * TICKS_PER_MS) {
        LOGW("TX safety deadline: forced TX off 1500 ms after PTT release");
        stop = 1;
    }
    if ((radio_tx_end && !radio_tx_hold) ||
        ((rep_st == 1 || radio.mode == RADIO_APRS || radio_ft8_on) && radio_tx_finished))
        radio_tx.until = now;           /* the terminator, CSBK wake-up, or APRS beacon sent */
    /* BK-IN: off once the keyer has been idle for the delay; and if our
     * DSP says nothing (BK-IN switched off meanwhile), after 2 s */
    if (by_key && (radio_tx.key_hold == 0 || !is_cw(radio.mode) ||
                   (radio_tx.key_hold < 0 && now - radio_tx.t0 > 2000u * TICKS_PER_MS)))
        radio_tx.until = now;
    if ((int32_t)(now - radio_tx.until) < 0 && !stop)
        return 1;
    if (radio_tx_hold && !radio_tx_end && !stop) {       /* a digital mode: its terminator first */
        radio_tx_end = 1;
        radio_tx.until = now + TX_TAIL_MAX_MS * TICKS_PER_MS;
        return 1;
    }
    radio_tx_end = 0;
    ptt_rel_armed = 0;
    memcpy(radio_tx.sub_tx, sublink_regs() + 0x20, sizeof radio_tx.sub_tx);
    tx_off();
    radio_tx.on = 0;
    radio_tx_finished = 0;
    radio_tx_fold = RADIO_FOLD_NONE;
    radio_tx_swr = -1;
    radio_tx.ms = (now - radio_tx.t0) / TICKS_PER_MS;
    LOGI("TX off after %lu ms: FORL %d max %d, REFL %d max %d, IDL %d max %d (idle %d %d %d)",
         (unsigned long)radio_tx.ms, radio_tx.now[0], radio_tx.max[0], radio_tx.now[1], radio_tx.max[1],
         radio_tx.now[2], radio_tx.max[2], radio_tx.idle[0], radio_tx.idle[1], radio_tx.idle[2]);
    if (rep_st == 1 && by_ptt) {        /* CSBK wake-up done: listen for repeater CACH */
        rep_st = 2;
        rep_t0 = now;
    }
    return 0;
}

/* a frequency and a mode together (a band key changes both): the values,
 * then the count, which radio_poll() watches */
void radio_request(uint32_t hz, int mode)
{
    radio_want_hz = hz;
    radio_want_mode = mode;
    __asm__ volatile("dmb" ::: "memory");
    radio_want_seq++;
}

void radio_poll(void)
{
    static unsigned done;
    int v = radio_want_volume, rf = radio_want_rf_gain, span = radio_want_scope_khz;

    if (radio_hold && !radio_tx.on) {   /* an FPGA on trial: the link is not ours */
        radio_held = 1;
        return;
    }
    radio_held = 0;
    if (tx_poll())
        return;                         /* transmitting: the rest after */

    if (radio_want_seq != done) {
        uint32_t hz;
        int mode;

        done = radio_want_seq;
        __asm__ volatile("dmb" ::: "memory");
        hz = radio_want_hz;
        mode = radio_want_mode >= 0 ? radio_want_mode : radio.mode;
        if ((hz != radio.hz || mode != radio.mode) && radio_set(hz, mode) < 0) {
            radio_want_hz = radio.hz;   /* not possible: back to what it is */
            radio_want_mode = radio.mode;
        }
    }
    if (v >= 0 && v != radio.volume)
        radio_volume(v);
    if ((v = radio_want_bt_volume) >= 0 && v != radio.bt_volume)
        radio_bt_volume(v);
    if (dsp_from_sd && radio_mic_gain != mic_sent)
        mic_word();                     /* ours: MIC GAIN while receiving too (loopback) */
    bt_audio_words();
    if (rf >= 0 && rf != radio.rf_gain)
        radio_rf_gain(rf);
    if (radio_want_scope_hi) {          /* FIX edges by hand: the span between */
        uint32_t lo = radio_want_scope_lo, hi = radio_want_scope_hi;

        radio_want_scope_hi = 0;
        if (hi > lo && hi - lo >= 1000) {
            radio.scope_fix = 1;
            radio_scope_span((int)((hi - lo) / 1000));
            radio.scope_lo = lo;
            radio.scope_hi = hi;
            if (radio.rx)
                scope_window(radio_rx_hz(radio.hz));
        }
    }
    if (span > 0) {                     /* once: a span held to the most */
        radio_want_scope_khz = -1;      /* (radio_scope_max_khz) is not asked */
        if (span != radio.scope_khz)    /* for again and again */
            radio_scope_span(span);
    }
    if ((v = radio_want_scope_fix) >= 0) {
        radio_want_scope_fix = -1;
        radio_scope_fix(v);
    }
    if (radio_want_rit_on >= 0 || radio_want_rit != RADIO_RIT_NONE) {
        int on = radio_want_rit_on, hz = radio_want_rit;

        radio_want_rit_on = -1;
        radio_want_rit = RADIO_RIT_NONE;
        radio_rit(on, hz != RADIO_RIT_NONE ? hz : radio.rit);
    }
    /* filter, AGC, P.AMP, NB/NR/notch: taken once, then -1 again */
    if (radio_want_filter > 0) {
        radio_want_filter = 0;
        filter_send();
    }
    if ((v = radio_want_agc) >= 0) {
        radio_want_agc = -1;
        radio_agc(v);
    }
    if ((v = radio_want_preamp) >= 0) {
        radio_want_preamp = -1;
        radio_preamp(v);
    }
    if (radio_want_nb >= 0 || radio_want_nr >= 0 || radio_want_notch >= 0) {
        int nb = radio_want_nb, nr = radio_want_nr, notch = radio_want_notch;

        radio_want_nb = radio_want_nr = radio_want_notch = -1;
        radio_funcs(nb, nr, notch);
    }
    if ((v = radio_want_fcal) >= 0) {   /* ours: the calibration's IQ (src/dsp/fcal.c) */
        radio_want_fcal = -1;
        cmd(0x72000000u | (uint32_t)(v & 1));
    }
    if ((v = radio_want_audio) >= 0) {  /* ours: the web page's audio, 48 kHz / 3 */
        radio_want_audio = -1;
        cmd(0x7F000000u | (v ? 3u : 0u));
    }
    if ((v = radio_want_ft8) >= 0) {
        radio_want_ft8 = -1;
        if (v && dsp_from_sd)
            cmd(0x73020602u);
        cmd(0x63000000u | (uint32_t)(v & 1));
    }
    if ((v = radio_want_net_mic) >= 0) { /* ours: 8 kHz mic stream for MMDVM TX (0W RF) */
        radio_want_net_mic = -1;
        if (v && dsp_from_sd)
            mic_word();
        cmd(0x65000000u | (uint32_t)(v & 1));
    }
    if (want_ctcss_dirty && radio.rx) {
        want_ctcss_dirty = 0;
        send_ctcss_words(radio.mode);
    }
    if (radio.rx && radio_status_on) {
        status_words();
        squelch();
    }
}
