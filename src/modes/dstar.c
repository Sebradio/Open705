/* D-STAR (DV, GMSK 4800 bit/s) on the ARM: the receiver that was the
 * SHARC's (dsp/dv/rx_dstar.c, as OpenDMR's dstar_radio.c) and a
 * transmitter.
 *
 * Receiving: the discriminator at 24 kHz into dstar_demod.c (5 samples a
 * bit), dstar_core.c the radio header and the voice frames (AMBE + slow
 * data), each AMBE frame to the vocoder (modes.h dv_voice, codec 2:
 * D-STAR's AMBE 3600x2400). The calls, as dstar_radio.c follows them:
 *   - a call starts with a radio header whose P_FCS is right, or late,
 *     with voice frames: at the data sync's frame when that sync was
 *     right, or at once when the frame after an exact data sync needed at
 *     most one correction;
 *   - every voice frame of a call is played;
 *   - it is over with the end pattern, when the syncs are lost, or with
 *     no frame for CALL_TIMEOUT.
 *
 * Transmitting, as OpenDMR's dstar_radio.c: TX_LEAD bits of bit sync
 * (1010...), the frame sync, the radio header (MY TX_MY1, YOUR CQCQCQ,
 * DIRECT both repeaters), then a voice frame every 20 ms: the transmit
 * audio at 8 kHz through vocoder/ambe_enc.c's D-STAR encoder, the slow
 * data with the header resent and the data sync every 21st frame. A frame
 * not encoded when its bits are due: D-STAR's silence (underruns). The
 * bits through txmod.c's GMSK (BT 0.5, +-1200 Hz), at 24 kHz. The end
 * (tx_stop(), as dstar_radio.c): the audio no longer encoded, the frames
 * queued sent, then the end pattern. */
#include <string.h>
#include "modes.h"
#include "dstar.h"
#include "dstar_core.h"
#include "dstar_demod.h"
#include "dv_call.h"
#include "txmod.h"
#include "ambe.h"
#include "settings.h"

#define RATE LINK_RATE
#define CALL_TIMEOUT (300 * (RATE / 1000))     /* samples: 15 frames (dstar_radio.c's) */

#if RATE != 5 * 4800
#error "dstar_demod.c takes 5 samples a bit"
#endif

struct dstar_stats dstar_stats;

/* ---- receiving ---- */

static dstar_demod demod;
static dstar_rx drx;
static int active;              /* a call is played */
static int header_seen;         /* this transmission's header received */
static uint32_t now;            /* samples since the start */
static uint32_t last_frame;     /* now at the call's last frame */
static char sent[6][DSTAR_MSG_LEN + 1]; /* the fields sent, DV_T_SRC .. DV_T_MSG */

static void call_begin(void)
{
    if (!active) {
        active = 1;
        dstar_stats.calls++;
        memset(sent, 0, sizeof sent);
        dv_call_begin(DV_MODE_DSTAR);
    }
    last_frame = now;
}

static void call_end(void)
{
    if (active) {
        active = 0;
        dv_call_end();
    }
}

/* a field to the display, when it changed */
static void field(int f, const char *v)
{
    char *was = sent[f - DV_T_SRC];
    int n = (int)strlen(v);

    if (!strcmp(v, was))
        return;
    if (n > DSTAR_MSG_LEN)
        n = DSTAR_MSG_LEN;
    memcpy(was, v, (unsigned)n);
    was[n] = 0;
    dv_call_text(f, v, n);
}

/* the header's callsigns (received, or resent in the slow data), as
 * OpenDMR's dstar_radio.c takes them */
static void take_header(void)
{
    char c[9];

    if (!active)
        return;
    dstar_field(&drx.header[DSTAR_H_MY1], 8, c);
    field(DV_T_SRC, c);
    dstar_field(&drx.header[DSTAR_H_MY2], 4, c);
    field(DV_T_SFX, c);
    dstar_field(&drx.header[DSTAR_H_YOUR], 8, c);
    field(DV_T_DST, c);
    dstar_field(&drx.header[DSTAR_H_RPT1], 8, c);
    field(DV_T_RPT1, c);
    dstar_field(&drx.header[DSTAR_H_RPT2], 8, c);
    field(DV_T_RPT2, c);
}

static void on_voice(void)
{
    int n = (drx.voice_n + 20) % 21;    /* the frame just in (0: the one with the data sync) */

    if (!active) {
        /* late entry (dstar_radio.c): noise matches a data sync within a
         * bit every ~10 s, so the frames found that way wait for the next
         * sync, unless that sync was exact and the first frame's AMBE
         * needed at most one correction */
        uint8_t d49[49];
        int sure = n == 1 && drx.late_sync_errors == 0 && ambe_dstar_decode_frame(drx.voice, d49) <= 1;

        if (!header_seen && !(n == 0 && drx.sync_ok) && !sure)
            return;
        call_begin();
        if (drx.header_ok)              /* resent in the slow data before */
            take_header();
    }
    last_frame = now;
    if (dv_voice)
        dv_voice(2, drx.voice, 9);
    dstar_stats.voice++;
    if (drx.header_resent)
        take_header();
    if (drx.msg_new)
        field(DV_T_MSG, drx.msg);
}

static void on_bit(void *ctx, int bit)
{
    (void)ctx;
    if (bit == DSTAR_DEMOD_LOST) {
        dstar_rx_reset(&drx);
        header_seen = 0;
        return;
    }
    switch (dstar_rx_bit(&drx, bit)) {
    case DSTAR_RX_HEADER:
        dstar_stats.headers++;
        if (!drx.header_ok)
            dstar_stats.headers_bad++;
        header_seen = drx.header_ok;
        if (drx.header_ok) {
            call_begin();
            take_header();
        }
        break;
    case DSTAR_RX_VOICE:
        on_voice();
        break;
    case DSTAR_RX_END:
    case DSTAR_RX_LOST:
        header_seen = 0;
        call_end();
        break;
    default:
        break;
    }
}

static void dstar_rx_start(void)
{
    dstar_demod_init(&demod, on_bit, NULL);
    dstar_rx_init(&drx);
    call_end();
    header_seen = 0;
    now = last_frame = 0;
}

static void dstar_rx_samples(const int16_t *x, int n)
{
    dstar_demod_samples(&demod, x, n);
    now += (uint32_t)n;
    dstar_stats.syncs = demod.syncs;
    dstar_stats.lost = demod.lost;
    dstar_stats.syncs_missed = drx.syncs_missed;
    if (active && now - last_frame >= CALL_TIMEOUT)
        call_end();
    dv_call_tick(now / (RATE / 1000));
}

/* ---- transmitting ---- */

#define TX_LEAD 64              /* bits of bit sync (dstar_radio.c's) */
#define QN 12                   /* AMBE frames queued at most */

static struct txmod mod;
static ambe_encoder enc;
static uint8_t header[DSTAR_HEADER_BYTES];
static uint8_t bits[TX_LEAD + DSTAR_SYNC_BITS + DSTAR_HEADER_BITS];     /* being sent, a bit a byte */
static int bit_n, bit_i;        /* how many, the next */
static uint32_t frames;         /* voice frames begun (the slow data's count) */
static int ending, done;        /* tx_stop() asked; the end pattern sent */
static int end;                 /* bits is the end pattern */
static uint8_t silence[9];      /* D-STAR's silence frame (the encoder's) */
static int16_t pcm[AMBE_N];
static int nin;
static uint8_t queue[QN][9];
static int q_rd, q_n;

/* the next voice frame's 96 bits: its AMBE (queued, or silence) and slow data */
static void voice_frame(void)
{
    uint8_t f[12];

    if (q_n) {
        memcpy(f, queue[q_rd], 9);
        q_rd = (q_rd + 1) % QN;
        q_n--;
    } else {
        memcpy(f, silence, 9);
        dstar_stats.underruns++;
    }
    dstar_tx_slow_data(header, "", frames, &f[9]);
    dstar_bits_of(f, 12, bits);
    bit_n = DSTAR_FRAME_BITS;
    bit_i = 0;
    frames++;
    dstar_stats.tx_frames++;
}

/* the next bit as +-1; 0 nothing more (the end pattern sent) */
static float next_bit(void)
{
    if (done)
        return 0.0f;
    if (bit_i == bit_n) {
        if (end) {                      /* the end pattern was the last */
            done = 1;
            return 0.0f;
        }
        if (ending && !q_n) {           /* nothing queued: the end */
            memcpy(bits, dstar_end_pattern, DSTAR_END_BITS);
            bit_n = DSTAR_END_BITS;
            bit_i = 0;
            end = 1;
        } else {
            voice_frame();
        }
    }
    return bits[bit_i++] ? 1.0f : -1.0f;
}

static void dstar_tx_start(void)
{
    int16_t zero[AMBE_N];
    int n = 0;

    txmod_gmsk(&mod, RATE, 4800, 0.5f, 1200.0f);
    ambe_enc_init_dstar(&enc);
    memset(zero, 0, sizeof zero);
    for (int i = 0; i <= AMBE_ENC_DELAY; i++)   /* the silence frame, for underruns */
        ambe_enc_frame(&enc, zero, silence);
    ambe_enc_init_dstar(&enc);
    nin = 0;
    q_rd = q_n = 0;
    {
        struct settings s;              /* who we are: SET > My Station (MY1, MY2) */

        settings_get(&s);
        dstar_header_make(header, s.my_call, s.my_note, "CQCQCQ", "DIRECT", "DIRECT");
    }
    for (; n < TX_LEAD; n++)
        bits[n] = (uint8_t)!(n & 1);    /* 1010... */
    memcpy(&bits[n], dstar_frame_sync, DSTAR_SYNC_BITS);
    n += DSTAR_SYNC_BITS;
    dstar_header_encode(header, &bits[n]);
    bit_n = n + DSTAR_HEADER_BITS;
    bit_i = 0;
    frames = 0;
    ending = done = end = 0;
    dstar_stats.tx_starts++;
}

static void dstar_tx_stop(void)
{
    ending = 1;
}

/* a sample of the audio into the encoder; its frames into the queue */
static void encode(int16_t mic)
{
    pcm[nin++] = mic;
    if (nin == AMBE_N) {
        uint8_t f[9];

        nin = 0;
        if (ambe_enc_frame(&enc, pcm, f) && q_n < QN) {
            memcpy(queue[(q_rd + q_n) % QN], f, 9);
            q_n++;
        }
    }
}

static int dstar_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    int a = mic < 0 ? -mic : mic;

    if (a > dstar_stats.tx_peak)
        dstar_stats.tx_peak = a;
    if (!ending)                        /* the audio after the end: not sent */
        encode(mic);
    for (int i = 0; i < LINK_TX_PER; i++) {
        float hz = txmod_sample(&mod, next_bit);
        int d = (int)(hz * (32767.0f / LINK_DEV_FULL));

        out[i] = (int16_t)(d > 32767 ? 32767 : d < -32767 ? -32767 : d);
    }
    return !done;
}

const struct dv_mode dv_dstar = {
    "D-STAR", dstar_rx_start, dstar_rx_samples, dstar_tx_start, dstar_tx_sample, dstar_tx_stop
};
