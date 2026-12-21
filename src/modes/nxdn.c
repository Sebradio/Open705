/* NXDN on the ARM, NXDN48 (2400 symbols/s, 6.25 kHz) and NXDN96 (4800,
 * 12.5 kHz): the receiver that was the SHARC's (dsp/dv/rx_nxdn.c, as
 * OpenDMR's nxdn_radio.c) and a transmitter.
 *
 * Receiving: the discriminator at 24 kHz into nxdn_core.c (10 samples a
 * symbol NXDN48, 5 NXDN96), which finds the frames and decodes them; the
 * calls without filters (RAN, a unit called): every call is played.
 *   - A frame counts when its LICH's parity holds, or, in a call, when it
 *     carries voice (coasting through a bad LICH).
 *   - A call starts with a frame whose SACCH or FACCH1 CRC holds: the
 *     LICH's parity alone holds one time in two by chance, and noise
 *     would be played as voice.
 *   - Its frames' voice (two halves of two AMBE+2 frames each) goes to
 *     the vocoder (modes.h dv_voice, codec 1).
 *   - It is over with a TX_REL (in a FACCH1 or the SACCH superframe), or
 *     with no voice for CALL_TIMEOUT.
 *
 * Transmitting, as OpenDMR's nxdn_radio.c: TX_LEAD symbols of +3 -3, the
 * preamble and a first frame with the VCALL in both FACCH1s, then frames
 * of 4 AMBE+2 frames (80 ms of voice) with the VCALL in their SACCH
 * superframe; the transmit audio at 8 kHz through vocoder/ambe_enc.c. A
 * frame NXDN48 is 80 ms, the voice's pace; NXDN96's 40 ms, so there each
 * voice frame follows a frame of the VCALL in both FACCH1s (as the
 * commercial repeater OpenDMR heard sends them: voice every other frame).
 * A frame goes out as far as its voice is encoded (built again as each
 * AMBE frame comes); one not there when its symbols are due goes as
 * silence (underruns). The symbols through txmod.c's root raised cosine
 * 0.2 and a one-symbol hold (TS 1-A's transmit filter), 350 Hz a unit
 * NXDN48 (+-1050 Hz), 800 NXDN96 (+-2400), at 24 kHz. RAN TX_RAN, source
 * TX_SRC, group TX_DST. The end (tx_stop(), as nxdn_radio.c): the audio
 * no longer encoded, the frames queued sent, the voice frame finished
 * with silence, then the last frame (nxdn_tx_end(): the TX_REL). */
#include <string.h>
#include "modes.h"
#include "nxdn.h"
#include "nxdn_core.h"
#include "dv_call.h"
#include "txmod.h"
#include "ambe.h"
#include "settings.h"

#define RATE LINK_RATE
#define CALL_TIMEOUT (320 * (RATE / 1000))     /* samples: 4 NXDN48 frames */

#if NXDN_FS != LINK_RATE
#error "nxdn_core.c's rate is not the link's"
#endif

struct nxdn_stats nxdn_stats;

static int nxdn96;              /* the mode on: NXDN96, else NXDN48 */

/* ---- receiving ---- */

static nxdn_rx nxr;
static nxdn_sacch_super super;  /* the SACCH superframe being gathered */
static int active;              /* a call is played */
static uint32_t now;            /* samples since the start */
static uint32_t last_voice;     /* now at the last voice frame */
static int ran = -1;            /* the RAN of the last good SACCH */

static void call_begin(void)
{
    if (!active) {
        active = 1;
        last_voice = now;
        nxdn_stats.calls++;
        dv_call_begin(nxdn96 ? DV_MODE_NXDN96 : DV_MODE_NXDN48);
    }
}

static void call_end(void)
{
    memset(&super, 0, sizeof super);
    if (active) {
        active = 0;
        dv_call_end();
    }
}

/* a VCALL or a TX_REL, from a FACCH1 or the SACCH superframe */
static void message(const uint8_t *msg, int len)
{
    uint8_t type;
    uint16_t src, dst;

    if (!nxdn_msg_call(msg, len, &type, &src, &dst))
        return;
    if ((msg[0] & 0x3F) == NXDN_MSG_TX_REL) {
        call_end();
    } else {
        /* the VCALL: its call type 0 broadcast, 1 group, 4 individual */
        call_begin();
        dv_call_ids(type == 1 ? DV_F_GROUP : type == 0 ? DV_F_ALL : 0, src, dst, ran < 0 ? 0 : ran, 0);
    }
}

static void on_frame(void *ctx, const nxdn_frame_t *f)
{
    uint8_t msg[9];

    (void)ctx;
    nxdn_stats.frames++;
    if (!f->lich_ok) {
        nxdn_stats.lich_bad++;
        if (!active || !f->halves)
            return;
    }
    if (f->sacch_ok) {
        ran = f->sacch_sr & 0x3F;
        nxdn_stats.sacchs++;
        if (!active)
            call_begin();       /* the call begins now, its VCALL or not */
    }
    if (nxdn_sacch_add(&super, f, msg))
        message(msg, 9);
    for (int h = 0; h < 2; h++)
        if (f->facch_ok & (1u << h)) {
            nxdn_stats.facchs++;
            message(f->facch[h], 10);
        }
    if (f->halves && (active || f->sacch_ok || f->facch_ok)) {
        call_begin();
        last_voice = now;
        for (int k = 0; k < 4; k++)
            if (f->halves & (1u << (k / 2))) {
                if (dv_voice)
                    dv_voice(1, f->vch[k], 9);
                nxdn_stats.voice++;
            }
    }
}

static void rx_start(int is96)
{
    nxdn96 = is96;
    nxdn_rx_init(&nxr, on_frame, NULL, is96 != 0);
    ran = -1;
    call_end();
    now = last_voice = 0;
}

static void nxdn48_rx_start(void)
{
    rx_start(0);
}

static void nxdn96_rx_start(void)
{
    rx_start(1);
}

static void nxdn_rx_samples_(const int16_t *x, int n)
{
    nxdn_rx_samples(&nxr, x, n);
    now += (uint32_t)n;
    nxdn_stats.lost = nxr.lost_sync;
    nxdn_stats.hunts = nxr.hunts;
    if (active && now - last_voice >= CALL_TIMEOUT)
        call_end();
    dv_call_tick(now / (RATE / 1000));
}

/* ---- transmitting ---- */

static uint8_t  tx_ran = 1;
static uint16_t tx_src;          /* our ID (SET > My Station), at each start */
static uint16_t tx_dst = 1;      /* the group called */
static volatile uint8_t  mem_ovr, mem_ran;
static volatile uint16_t mem_tg;

void nxdn_set_mem_cfg(uint16_t tg, uint8_t ran)
{
    mem_tg = tg;
    mem_ran = ran & 63u;
    mem_ovr = 1;
}

void nxdn_clear_mem_cfg(void)
{
    mem_ovr = 0;
}

#define TX_RAN  tx_ran
#define TX_SRC  tx_src
#define TX_DST  tx_dst
#define TX_LEAD 144             /* symbols of +3 -3 before the preamble (nxdn_radio.c's) */
#define QN 12                   /* AMBE frames queued at most */
/* the frames' symbols: the FSW (10), LICH (8) and SACCH (30), then the 4
 * VCHs of 36 */
#define VCH_AT(k) (48 + 36 * (k))

static struct txmod mod;
static ambe_encoder enc;
static nxdn_tx tx;
static uint8_t syms[TX_LEAD + NXDN_PREAMBLE_SYMS + NXDN_FRAME_SYMS];   /* being sent */
static int sym_n, sym_i;        /* how many, the next */
static int voice_frame;         /* the frame in syms carries voice (built as it comes) */
static uint32_t voice_frames;   /* voice frames begun (the SACCH part) */
static int frames;              /* frames begun after the first */
static int ending, done;        /* tx_stop() asked; the TX_REL sent */
static int rel;                 /* syms is the TX_REL's frame */
static uint8_t vch[4][9];       /* the voice frame's */
static int have;                /* AMBE frames of it in vch */
static uint8_t silence[9];      /* our encoder's silent frame */
static int16_t pcm[AMBE_N];
static int nin;
static uint8_t queue[QN][9];
static int q_rd, q_n;

static void voice_make(void)
{
    tx.frames = voice_frames - 1;       /* its SACCH part: the frame's number */
    nxdn_tx_voice(&tx, (const uint8_t(*)[9])vch, syms);
}

/* a frame of the VCALL in both FACCH1s and the single SACCH (NXDN96,
 * between the voice frames): as nxdn_tx_begin()'s first frame */
static void vcall_make(void)
{
    uint8_t mid[144];
    uint32_t part = 0;

    nxdn_tx_facch1(tx.vcall, mid);
    memcpy(&mid[72], mid, 72);
    for (int i = 0; i < 18; i++)        /* the VCALL's first 18 bits */
        part = part << 1 | ((tx.vcall[i >> 3] >> (7 - (i & 7))) & 1u);
    nxdn_tx_frame(NXDN_LICH_FIRST, tx.ran, part, mid, syms);
}

/* the next symbol (dibit) to send; -1 nothing more (the TX_REL sent) */
static int next_dibit(void)
{
    if (done)
        return -1;
    if (sym_i == sym_n && rel) {        /* the TX_REL was the last */
        done = 1;
        return -1;
    }
    if (sym_i == sym_n && ending && !q_n) {     /* nothing queued: the end */
        sym_n = nxdn_tx_end(&tx, syms);
        sym_i = 0;
        voice_frame = 0;
        rel = 1;
        nxdn_stats.tx_frames++;
    } else if (sym_i == sym_n) {        /* the next frame */
        sym_i = 0;
        sym_n = NXDN_FRAME_SYMS;
        voice_frame = !nxdn96 || (frames & 1);
        frames++;
        nxdn_stats.tx_frames++;
        if (voice_frame) {
            have = 0;
            voice_frames++;
        } else {
            vcall_make();
        }
    }
    if (voice_frame) {
        int changed = 0;

        /* its voice as it is encoded, in order; a frame still missing
         * when its symbols are due: silence in its place */
        while (have < 4 && q_n) {
            memcpy(vch[have++], queue[q_rd], 9);
            q_rd = (q_rd + 1) % QN;
            q_n--;
            changed = 1;
        }
        while (have < 4 && sym_i >= VCH_AT(have)) {
            memcpy(vch[have++], silence, 9);
            if (!ending)                /* the end's silence is no underrun */
                nxdn_stats.underruns++;
            changed = 1;
        }
        if (changed || sym_i == 0) {
            for (int j = have; j < 4; j++)      /* not in yet: built again later */
                memcpy(vch[j], silence, 9);
            voice_make();
        }
    }
    return syms[sym_i++] & 3;
}

static float next_symbol(void)
{
    static const float level[4] = { 1.0f, 3.0f, -1.0f, -3.0f };   /* 00 +1, 01 +3, 10 -1, 11 -3 */
    int d = next_dibit();

    return d < 0 ? 0.0f : level[d];
}

static void tx_start(void)
{
    struct settings s;

    settings_get(&s);
    tx_src = s.nxdn_id;
    if (mem_ovr) {
        tx_dst = mem_tg ? mem_tg : (s.nxdn_tx_tg ? s.nxdn_tx_tg : 1u);
        tx_ran = mem_ran ? (mem_ran & 63u) : (uint8_t)(s.nxdn_tx_ran ? (s.nxdn_tx_ran - 1) & 63 : 1);
    } else {
        tx_dst = s.nxdn_tx_tg ? s.nxdn_tx_tg : 1u;
        tx_ran = (uint8_t)(s.nxdn_tx_ran ? (s.nxdn_tx_ran - 1) & 63 : 1);
    }
    int16_t zero[AMBE_N];

    if (nxdn96)
        txmod_rrc_held(&mod, RATE, 4800, 0.2f, 800.0f);
    else
        txmod_rrc_held(&mod, RATE, 2400, 0.2f, 350.0f);
    ambe_enc_init(&enc);
    memset(zero, 0, sizeof zero);
    for (int i = 0; i <= AMBE_ENC_DELAY; i++)   /* a silent frame, for underruns */
        ambe_enc_frame(&enc, zero, silence);
    ambe_enc_init(&enc);
    nin = 0;
    q_rd = q_n = 0;
    for (int i = 0; i < TX_LEAD; i++)
        syms[i] = (i & 1) ? 3 : 1;      /* +3, -3 */
    sym_n = TX_LEAD + nxdn_tx_begin(&tx, TX_SRC, TX_DST, TX_RAN, NXDN_CALL_GROUP, &syms[TX_LEAD]);
    sym_i = 0;
    voice_frame = 0;
    voice_frames = 0;
    frames = 0;
    ending = done = rel = 0;
    nxdn_stats.tx_starts++;
}

static void tx_stop(void)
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

static int tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    int a = mic < 0 ? -mic : mic;

    if (a > nxdn_stats.tx_peak)
        nxdn_stats.tx_peak = a;
    if (!ending)                        /* the audio after the end: not sent */
        encode(mic);
    for (int i = 0; i < LINK_TX_PER; i++) {
        float hz = txmod_sample(&mod, next_symbol);
        int d = (int)(hz * (32767.0f / LINK_DEV_FULL));

        out[i] = (int16_t)(d > 32767 ? 32767 : d < -32767 ? -32767 : d);
    }
    return !done;
}

const struct dv_mode dv_nxdn48 = {
    "NXDN48", nxdn48_rx_start, nxdn_rx_samples_, tx_start, tx_sample, tx_stop
};

const struct dv_mode dv_nxdn96 = {
    "NXDN96", nxdn96_rx_start, nxdn_rx_samples_, tx_start, tx_sample, tx_stop
};
