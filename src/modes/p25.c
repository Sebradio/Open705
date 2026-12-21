/* P25 Phase 1 on the ARM: the receiver that was the SHARC's
 * (dsp/dv/rx_p25.c, as OpenDMR's p25_radio.c) and a transmitter.
 *
 * Receiving: the discriminator at 24 kHz into p25_demod.c (C4FM, P25's
 * frame sync), p25_frame.c's receiver takes the dibits one by one (sync,
 * NID, status dibits, data units), and each IMBE frame of an LDU goes to
 * the vocoder (modes.h dv_voice, codec 3) as soon as it is in, not 180 ms
 * later with the whole LDU. The calls, without filters (NAC, talk groups)
 * and without trunking: every call on the channel is played, except an
 * encrypted one (no key):
 *   - a call starts with an HDU or an LDU;
 *   - its LDUs' voice frames are played;
 *   - it is over with a TDU or TDULC, or with no LDU for CALL_TIMEOUT.
 *
 * Transmitting, as OpenDMR's p25_radio.c: an HDU, then LDU1 and LDU2 in
 * turn, 9 IMBE frames each (the transmit audio at 8 kHz through
 * vocoder/imbe_ana.c's encoder). Each LDU goes out as far as its frames
 * encoded fix it (p25_tx_ldu_ready()): the HDU's 82.5 ms leave the first
 * frames time to come. A frame not there when its dibits are due: a
 * silent one (underruns). NAC TX_NAC, talk group TX_TGID, source TX_SRC,
 * the status dibits 10 ("unknown, for talkaround"). The dibits through
 * txmod.c's root raised cosine 0.2, 600 Hz a unit (+-1800 Hz), at 24 kHz.
 * The end (tx_stop(), as p25_radio.c): the audio no longer encoded, the
 * frames queued sent, the LDU finished with silence and an LDU2 the last
 * (an LDU1 is followed by one), then a TDU. */
#include <string.h>
#include "modes.h"
#include "p25.h"
#include "p25_demod.h"
#include "p25_frame.h"
#include "dv_call.h"
#include "txmod.h"
#include "imbe.h"
#include "settings.h"

#define RATE LINK_RATE
#define CALL_TIMEOUT (360 * (RATE / 1000))     /* samples: 2 LDUs */

struct p25_stats p25_stats;

/* ---- receiving ---- */

static p25_demod demod;
static p25_rx prx;
static int active;              /* a call is played */
static int encrypted;           /* ... but it is encrypted: not heard */
static int voiced;              /* voice frames of the LDU coming in played */
static uint32_t now;            /* samples since the start */
static uint32_t last_ldu;       /* now at the call's last LDU */

static void call_begin(void)
{
    if (!active) {
        active = 1;
        encrypted = 0;
        p25_stats.calls++;
        dv_call_begin(DV_MODE_P25);
    }
    last_ldu = now;
}

static void call_end(void)
{
    if (active) {
        active = 0;
        dv_call_end();
    }
}

static void voice(const uint8_t imbe[18])
{
    if (encrypted)
        return;
    if (dv_voice)
        dv_voice(3, imbe, 18);
    p25_stats.voice++;
}

/* an encryption sync: the call encrypted (its algorithm not "clear") */
static void es(const p25_es *e)
{
    if (e->ok)
        encrypted = e->algid != P25_ALGID_CLEAR && e->algid != 0;
}

/* the call's IDs: the HDU's talk group (no source yet), then each LDU1's
 * link control of a voice call (group 0x00, unit to unit 0x03; standard
 * MFID), as OpenDMR's p25_radio.c takes them */
static void call_ids(const p25_frame *f, int duid)
{
    const p25_lc *lc = &f->lc;
    int crypt = encrypted ? DV_F_CRYPT : 0;

    if (duid == P25_DUID_HDU) {
        dv_call_ids(DV_F_GROUP | crypt, 0, f->tgid, (f->nac >> 8) & 0xFF, f->nac & 0xFF);
    } else if (lc->ok && !lc->protect && (lc->lco == 0x00 || lc->lco == 0x03)
               && (lc->mfid == 0x00 || lc->mfid == 0x01)) {
        dv_call_ids(lc->lco == 0x00 ? DV_F_GROUP | crypt : crypt, lc->src,
                    lc->lco == 0x00 ? lc->tgid : lc->dst, (f->nac >> 8) & 0xFF, f->nac & 0xFF);
    }
}

/* a whole data unit in */
static void unit(int duid)
{
    const p25_frame *f = &prx.frame;

    p25_stats.units++;
    p25_stats.last_nac = f->nac;
    switch (duid) {
    case P25_DUID_HDU:
        call_begin();
        es(&f->es);
        call_ids(f, duid);
        break;
    case P25_DUID_LDU1:
    case P25_DUID_LDU2:
        p25_stats.ldus++;
        call_begin();
        if (duid == P25_DUID_LDU2)
            es(&f->es);
        else if (!f->lc.ok)
            p25_stats.lc_bad++;
        else
            call_ids(f, duid);
        for (int k = voiced; k < 9; k++)       /* the ones not played as they came */
            voice(f->imbe[k]);
        break;
    case P25_DUID_TDU:
    case P25_DUID_TDULC:
        call_end();
        break;
    default:
        break;
    }
}

static void on_dibit(void *ctx, int dibit)
{
    int duid, ready;

    (void)ctx;
    if (dibit == P25_DEMOD_LOST) {
        p25_rx_init(&prx, P25_NAC_ANY);
        voiced = 0;
        return;
    }
    duid = p25_rx_dibit(&prx, (uint8_t)dibit);
    if (duid >= 0) {
        unit(duid);
        voiced = 0;
        return;
    }
    /* an LDU's voice frames as they come */
    ready = p25_rx_ldu_frames(&prx);
    if (ready < 0) {
        voiced = 0;
    } else if (ready > voiced) {
        call_begin();
        while (voiced < ready) {
            uint8_t imbe[18];

            p25_rx_ldu_frame(&prx, voiced++, imbe);
            voice(imbe);
        }
    }
}

static void p25_rx_start(void)
{
    p25_demod_init(&demod, on_dibit, NULL);
    p25_rx_init(&prx, P25_NAC_ANY);
    call_end();
    encrypted = voiced = 0;
    now = last_ldu = 0;
}

static void p25_rx_samples(const int16_t *x, int n)
{
    p25_demod_samples(&demod, x, n);
    now += (uint32_t)n;
    p25_stats.syncs = demod.syncs;
    p25_stats.lost = demod.lost;
    if (active && now - last_ldu >= CALL_TIMEOUT)
        call_end();
    dv_call_tick(now / (RATE / 1000));
}

/* ---- transmitting ---- */

static uint16_t tx_nac = 0x293;
static uint16_t tx_tgid = 1;
static volatile uint8_t  mem_ovr;
static volatile uint16_t mem_tg, mem_nac;

void p25_set_mem_cfg(uint16_t tg, uint16_t nac)
{
    mem_tg = tg;
    mem_nac = nac & 0x0FFFu;
    mem_ovr = 1;
}

void p25_clear_mem_cfg(void)
{
    mem_ovr = 0;
}

#define TX_NAC    tx_nac
#define TX_TGID   tx_tgid
static uint32_t tx_src;          /* our ID (SET > My Station), at each start */
#define TX_SRC  tx_src
#define TX_STATUS 2
#define QN 12                   /* IMBE frames queued at most */

static struct txmod mod;
static imbe_encoder enc;
static p25_lc lc;
static p25_es tx_es;
static uint8_t unit_d[P25_FRAME_MAX];   /* the data unit being sent, its dibits */
static int unit_len, unit_i;    /* its length (an LDU's: as far as ready), the next dibit */
static int ldu_n;               /* LDUs begun: LDU1 even, LDU2 odd; -1: the HDU */
static int ending, done;        /* tx_stop() asked; the TDU sent */
static int tdu;                 /* unit_d is the TDU */
static uint8_t ldu_imbe[9][18];
static int ldu_have;            /* frames of the LDU being sent in ldu_imbe */
static uint8_t silence[18];
static int16_t pcm[IMBE_N];
static int nin;
static uint8_t queue[QN][18];
static int q_rd, q_n;

static void ldu_make(void)
{
    static const uint8_t lsd[2];

    p25_tx_ldu(unit_d, TX_NAC, (ldu_n & 1) ? P25_DUID_LDU2 : P25_DUID_LDU1,
               (const uint8_t(*)[18])ldu_imbe, &lc, &tx_es, lsd, TX_STATUS);
}

/* the next dibit to send; -1 nothing more (the TDU sent) */
static int next_dibit(void)
{
    if (done)
        return -1;
    if (unit_i == P25_FRAME_MAX || unit_i == (ldu_n >= 0 && !tdu ? 864 : unit_len)) {
        if (tdu) {                      /* the TDU was the last */
            done = 1;
            return -1;
        }
        if (ending && ldu_n >= 0 && (ldu_n & 1) && !q_n) {
            unit_len = p25_tx_tdu(unit_d, TX_NAC, TX_STATUS);   /* an LDU2 over, nothing queued: the end */
            tdu = 1;
        } else {
            ldu_n++;                    /* the next LDU */
            ldu_have = 0;
            p25_stats.tx_ldus++;
        }
        unit_i = 0;
    }
    if (ldu_n >= 0 && !tdu) {
        int changed = 0;

        /* its frames as they are encoded, in order; one still missing
         * when its dibits are due: silence in its place */
        while (ldu_have < 9 && q_n) {
            memcpy(ldu_imbe[ldu_have++], queue[q_rd], 18);
            q_rd = (q_rd + 1) % QN;
            q_n--;
            changed = 1;
        }
        while (ldu_have < 9 && unit_i >= p25_tx_ldu_ready(ldu_have)) {
            memcpy(ldu_imbe[ldu_have++], silence, 18);
            if (!ending)                /* the end's silence is no underrun */
                p25_stats.underruns++;
            changed = 1;
        }
        if (changed || unit_i == 0)
            ldu_make();
    }
    return unit_d[unit_i++] & 3;
}

static float next_symbol(void)
{
    static const float level[4] = { 1.0f, 3.0f, -1.0f, -3.0f };   /* 00 +1, 01 +3, 10 -1, 11 -3 */
    int d = next_dibit();

    return d < 0 ? 0.0f : level[d];
}

static void p25_tx_start(void)
{
    struct settings s;

    settings_get(&s);
    tx_src = s.p25_id;
    if (mem_ovr) {
        tx_tgid = mem_tg ? mem_tg : (s.p25_tx_tg ? s.p25_tx_tg : 1u);
        tx_nac = mem_nac ? mem_nac : (s.p25_tx_nac ? (s.p25_tx_nac & 0x0FFFu) : 0x293u);
    } else {
        tx_tgid = s.p25_tx_tg ? s.p25_tx_tg : 1u;
        tx_nac = s.p25_tx_nac ? (s.p25_tx_nac & 0x0FFFu) : 0x293u;
    }
    uint8_t u[88];
    int16_t zero[IMBE_N];

    txmod_rrc(&mod, RATE, 4800, 0.2f, 600.0f);
    memset(&lc, 0, sizeof lc);
    lc.lco = 0x00;
    lc.tgid = TX_TGID;
    lc.src = TX_SRC;
    p25_lc_pack(&lc);
    memset(&tx_es, 0, sizeof tx_es);
    tx_es.algid = P25_ALGID_CLEAR;
    imbe_enc_init(&enc);                /* a silent frame, for underruns */
    memset(zero, 0, sizeof zero);
    while (!imbe_enc_frame(&enc, zero, u))
        ;
    imbe_encode_frame(u, silence);
    imbe_enc_init(&enc);
    nin = 0;
    q_rd = q_n = 0;
    unit_len = p25_tx_hdu(unit_d, TX_NAC, &tx_es, 0, TX_TGID, TX_STATUS);
    unit_i = 0;
    ldu_n = -1;
    ending = done = tdu = 0;
    p25_stats.tx_starts++;
}

static void p25_tx_stop(void)
{
    ending = 1;
}

/* a sample of the audio into the encoder; its frames into the queue */
static void encode(int16_t mic)
{
    pcm[nin++] = mic;
    if (nin == IMBE_N) {
        uint8_t u[88];

        nin = 0;
        if (imbe_enc_frame(&enc, pcm, u) && q_n < QN) {
            imbe_encode_frame(u, queue[(q_rd + q_n) % QN]);
            q_n++;
        }
    }
}

static int p25_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    int a = mic < 0 ? -mic : mic;

    if (a > p25_stats.tx_peak)
        p25_stats.tx_peak = a;
    if (!ending)                        /* the audio after the end: not sent */
        encode(mic);
    for (int i = 0; i < LINK_TX_PER; i++) {
        float hz = txmod_sample(&mod, next_symbol);
        int d = (int)(hz * (32767.0f / LINK_DEV_FULL));

        out[i] = (int16_t)(d > 32767 ? 32767 : d < -32767 ? -32767 : d);
    }
    return !done;
}

const struct dv_mode dv_p25 = {
    "P25", p25_rx_start, p25_rx_samples, p25_tx_start, p25_tx_sample, p25_tx_stop
};
