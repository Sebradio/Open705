/* DMR on the ARM: the receiver that was the SHARC's (dsp/dv/rx_dmr.c,
 * as OpenDMR's dmr_soft.c follows calls) and a transmitter.
 *
 * Receiving: the discriminator at 24 kHz into dmr_demod.c (the bursts of
 * the TDMA time line), dmr_l2.c their fields. Which calls are played,
 * without filters (colour code, timeslot, talk groups) and without data:
 *   - a call on a timeslot starts with its voice LC header, an embedded
 *     LC, or a voice burst A (its sync): the first one starting is
 *     played, the other timeslot's calls are not until it is over;
 *   - its voice bursts are followed through the superframe (A with its
 *     sync, then B - F by their EMB); two bad EMBs in a row, or an A
 *     without its sync that does not look like a voice burst, lose it;
 *   - the call is over with its terminator, or with no voice burst for
 *     CALL_TIMEOUT (LOST_TIMEOUT once its superframe is lost).
 * Each voice burst's three AMBE+2 frames go to the vocoder (modes.h
 * dv_voice, codec 1).
 *
 * Transmitting: a mobile's direct call (MS sourced syncs, as a DMR
 * simplex radio sends), timeslot TX_TS, colour code TX_CC, a group call
 * from TX_SRC to TX_DST: the transmit audio at 8 kHz through the AMBE+2
 * encoder (vocoder/ambe_enc.c) a 20 ms frame at a time, the frames through
 * a small queue to the bursts; first VOICE_HEADERS voice LC headers, then
 * voice superframes (A with its sync, B - E the embedded LC, F a null
 * one). A burst every 60 ms: in its 30 ms slot 12 symbols of guard time
 * and its 132 symbols, the other slot nothing (the frequency at 0); the
 * carrier stays on (the SHARC's FM). The symbols through txmod.c's root
 * raised cosine 0.2, 648 Hz a unit (+-1944 Hz), at 24 kHz. The end
 * (tx_stop(), as dmr_soft.c): the audio no longer encoded, the frames
 * queued sent, the superframe finished with silence (to its F), then the
 * terminator with LC. */
#include <string.h>
#include "board.h"
#include "modes.h"
#include "dmr.h"
#include "dmr_demod.h"
#include "dmr_l2.h"
#include "dv_call.h"
#include "txmod.h"
#include "ambe.h"
#include "settings.h"

#define RATE LINK_RATE
#define CALL_TIMEOUT (400 * (RATE / 1000))     /* samples */
#define LOST_TIMEOUT (150 * (RATE / 1000))
#define A_MSE_MAX 77            /* an A without its SYNC taken when its
                                   symbols fit under 0.30 level^2 */

struct dmr_stats dmr_stats;

/* ---- receiving ---- */

struct slot {
    int active;                 /* a call followed */
    int pos;                    /* the last voice burst's place in the superframe: 0 A .. 5 F; -1 none */
    int bad_emb;                /* bursts in a row without a good EMB */
    int cc;                     /* the voice's colour code; -1 not yet */
    dmr_emb_lc emb;
    uint32_t last;              /* the last voice burst or header (now) */
};

static dmr_demod dmd;
static struct slot slots[2];
static int playing;             /* the timeslot played; -1 none */
static int phase;               /* the timeslot of burst n: (n + phase) & 1 */
static uint32_t burst_n;
static uint32_t now;            /* samples since the start */

/* Repeater downlink TDMA clock tracking (locked from BS_VOICE / BS_DATA CACH,
 * validated with OpenDMR's consecutive BS burst run + Color Code check) */
static volatile struct {
    uint32_t ts1_ticks;         /* hardware ticks() when a TS1 BS burst finished */
    uint32_t seen_ticks;        /* hardware ticks() of last BS burst */
    uint32_t seq;               /* incremented on every BS burst */
    uint32_t run;               /* consecutive BS bursts since last gap / reset */
    int      cc;                /* observed BS colour code 0..15, or -1 */
} dmr_bs = { 0, 0, 0, 0, -1 };

int dmr_bs_downlink_ok(uint32_t max_age_ms, int want_cc, int min_run)
{
    uint32_t s = dmr_bs.seq;

    if (!s || dmr_bs.run < (uint32_t)min_run)
        return 0;
    if ((ticks() - dmr_bs.seen_ticks) > max_age_ms * TICKS_PER_MS)
        return 0;
    if (want_cc >= 0 && dmr_bs.cc >= 0 && dmr_bs.cc != want_cc)
        return 0;
    return 1;
}

int dmr_bs_cc(void)
{
    if (!dmr_bs.seq || (ticks() - dmr_bs.seen_ticks) > 1000u * TICKS_PER_MS)
        return -1;
    return dmr_bs.cc;
}

uint32_t dmr_bs_run(void)
{
    if (!dmr_bs.seq || (ticks() - dmr_bs.seen_ticks) > 450u * TICKS_PER_MS)
        return 0;
    return dmr_bs.run;
}

uint32_t dmr_bs_age_ms(void)
{
    if (!dmr_bs.seq)
        return 0xFFFFFFFFu;
    return (ticks() - dmr_bs.seen_ticks) / TICKS_PER_MS;
}

uint32_t dmr_bs_seq(void)
{
    return dmr_bs.seq;
}

/* Exact ticks to wait from now() until tx_on() should fire so that our uplink
 * burst (after TX+RX pipeline latency tx_lead_ms) lands on want_ts (0=TS1, 1=TS2). */
uint32_t dmr_bs_slot_wait_ticks(int want_ts, int tx_lead_ms)
{
    uint32_t period = 60u * TICKS_PER_MS;
    uint32_t elapsed = (ticks() - dmr_bs.ts1_ticks) % period;
    int32_t target_ms = (want_ts ? 30 : 0) - tx_lead_ms;

    while (target_ms < 0)
        target_ms += 60;
    uint32_t target = (uint32_t)(target_ms % 60) * TICKS_PER_MS;
    return (target + period - elapsed) % period;
}

static void call_end(int ts)
{
    slots[ts].active = 0;
    slots[ts].pos = -1;
    if (playing == ts) {
        playing = -1;
        dv_call_end();
    }
}

static void call_start(int ts)
{
    struct slot *s = &slots[ts];

    s->last = now;
    if (!s->active) {
        s->active = 1;
        dmr_stats.calls++;
        if (playing < 0) {
            playing = ts;
            dv_call_begin(DV_MODE_DMR);
        }
    }
}

/* an LC of timeslot ts's call (a voice LC header, or the embedded LC):
 * shown, when it is the call played */
static void call_lc(int ts, const uint8_t *lc, int cc)
{
    dmr_lc_t l;

    if (playing != ts)
        return;
    dmr_lc_parse(lc, &l);
    if (l.flco != DMR_FLCO_GROUP && l.flco != DMR_FLCO_UNIT)
        return;                 /* not a voice call's LC */
    dv_call_ids(l.flco == DMR_FLCO_GROUP ? DV_F_GROUP : 0, l.src, l.dst, ts + 1, cc);
}

static void voice(const uint8_t *b)
{
    uint8_t ambe[3][DMR_AMBE_BYTES];

    dmr_voice_frames(b, ambe);
    for (int f = 0; f < 3; f++)
        if (dv_voice)
            dv_voice(1, ambe[f], DMR_AMBE_BYTES);
}

static void on_burst(void *ctx, const dmr_burst_t *b)
{
    uint32_t n = burst_n++;
    struct slot *s;
    int ts;

    (void)ctx;
    /* the timeslot: from a repeater's CACH, a direct mode sync, or (a
     * mobile's sync) timeslot 1 */
    if (DMR_SYNC_IS_BS(b->sync)) {
        uint8_t at, tc, lcss;

        if (dmr_tact(b->cach, &at, &tc, &lcss))
            phase = (int)((tc - n) & 1);
    } else if (b->sync == DMR_SYNC_TS1_VOICE || b->sync == DMR_SYNC_TS1_DATA
               || b->sync == DMR_SYNC_MS_VOICE || b->sync == DMR_SYNC_MS_DATA) {
        phase = (int)((0 - n) & 1);
    } else if (b->sync == DMR_SYNC_TS2_VOICE || b->sync == DMR_SYNC_TS2_DATA) {
        phase = (int)((1 - n) & 1);
    }
    ts = (int)((n + (uint32_t)phase) & 1);
    if (DMR_SYNC_IS_BS(b->sync)) {
        uint32_t t = ticks();
        uint8_t bcc, bdt;

        if (!dmr_bs.seq || (t - dmr_bs.seen_ticks) > 450u * TICKS_PER_MS) {
            dmr_bs.run = 1;
            dmr_bs.cc = -1;
        } else if (dmr_bs.run < 1000u) {
            dmr_bs.run++;
        }
        if (DMR_SYNC_IS_DATA(b->sync) && dmr_slot_type(b->bits, &bcc, &bdt))
            dmr_bs.cc = (int)bcc;
        dmr_bs.ts1_ticks = ts == 0 ? t : (t - 30u * TICKS_PER_MS);
        dmr_bs.seen_ticks = t;
        dmr_bs.seq++;
    } else if (b->sync != DMR_SYNC_NONE) {
        dmr_bs.run = 0;                 /* MS / direct mode sync, not a repeater */
        dmr_bs.cc = -1;
    }
    s = &slots[ts];

    if (DMR_SYNC_IS_DATA(b->sync)) {
        uint8_t cc, dt, lc[12];

        s->pos = -1;
        if (!dmr_slot_type(b->bits, &cc, &dt))
            return;
        if (dt == DMR_DT_VOICE_LC_HEADER && dmr_bptc196(b->bits, lc)
            && dmr_full_lc_check(lc, DMR_MASK_VOICE_LC_HEADER)) {
            dmr_stats.headers++;
            call_start(ts);
            call_lc(ts, lc, cc);
        } else if (dt == DMR_DT_TERMINATOR_LC && dmr_bptc196(b->bits, lc)
                   && dmr_full_lc_check(lc, DMR_MASK_TERMINATOR_LC) && s->active) {
            call_end(ts);
        }
        return;
    }

    /* a voice burst: A (its sync), or the next of the superframe followed */
    if (DMR_SYNC_IS_VOICE(b->sync)) {
        if (s->pos < 0)
            s->cc = -1;
        s->pos = 0;
        s->bad_emb = 0;
        call_start(ts);         /* late entry: no LC needed to play */
    } else if (s->pos >= 0) {
        s->pos = (s->pos + 1) % 6;
    } else {
        return;
    }
    if (s->pos > 0) {
        uint8_t cc, pi, lcss, frag[4], lc[9];

        /* a good EMB of the voice's colour code (a random word passes the
         * QR (16,7,6) one time in 4) */
        if (dmr_emb(b->bits, &cc, &pi, &lcss) && (s->cc < 0 || cc == s->cc)) {
            s->bad_emb = 0;
            s->cc = cc;
            if (dmr_bs.run > 0)
                dmr_bs.cc = (int)cc;
            dmr_embedded(b->bits, frag);
            if (dmr_emb_lc_add(&s->emb, lcss, frag, lc)) {
                call_start(ts);
                call_lc(ts, lc, cc);
            }
        } else {
            dmr_stats.bad_emb++;
            if (++s->bad_emb >= 2) {
                s->pos = -1;    /* the voice is over, or too weak */
                return;
            }
        }
    } else if (b->sync == DMR_SYNC_NONE && (s->bad_emb || b->mse > A_MSE_MAX)) {
        s->pos = -1;            /* an A without its sync: not voice */
        return;
    }
    dmr_stats.voice++;
    dmr_stats.last_mse = b->mse;
    if (s->active) {
        s->last = now;
        if (playing == ts)
            voice(b->bits);
    }
}

static void dmr_rx_start(void)
{
    dmr_demod_init(&dmd, on_burst, NULL);
    memset(slots, 0, sizeof slots);
    for (int ts = 0; ts < 2; ts++) {
        slots[ts].pos = -1;
        slots[ts].cc = -1;
        dmr_emb_lc_reset(&slots[ts].emb);
    }
    if (playing >= 0)
        dv_call_end();
    playing = -1;
    phase = 0;
    burst_n = 0;
    now = 0;
    dmr_bs.run = 0;
    dmr_bs.cc = -1;
}

static void dmr_rx_samples(const int16_t *x, int n)
{
    dmr_demod_samples(&dmd, x, n);
    now += (uint32_t)n;
    dmr_stats.syncs = dmd.syncs;
    dmr_stats.bursts = dmd.bursts;
    dmr_stats.lost = dmd.lost;
    for (int ts = 0; ts < 2; ts++) {
        uint32_t t = slots[ts].pos < 0 ? LOST_TIMEOUT : CALL_TIMEOUT;

        if (slots[ts].active && now - slots[ts].last >= t)
            call_end(ts);
    }
    dv_call_tick(now / (RATE / 1000));
}

/* ---- transmitting ---- */

static uint32_t tx_src;          /* our ID (SET > My Station), at each start */
static uint32_t tx_dst = 91;     /* talkgroup / private ID */
static uint8_t  tx_cc = 1;       /* colour code 0..15 */
static uint8_t  tx_priv;         /* 0 group, 1 private */
static uint8_t  tx_bp;           /* active TX Basic Privacy key (0 = clear) */
static int      tx_rep;          /* snapshot of dmr_tx_repeater at tx_start */

volatile int dmr_tx_repeater;    /* 0 simplex, 1 TDMA repeater voice, 2 CSBK 0x38 wake-up */
int dmr_tx_lead_ms = 93;         /* total RX+TX pipeline lead compensation (ms) */
int dmr_tx_tdma_gate = 1;        /* 1: 30/30 ms RF gating on repeater TX */

/* Active memory channel override (0 = VFO mode; BP is strictly channel-only) */
static volatile uint8_t  mem_ovr;
static volatile uint32_t mem_tg;
static volatile uint8_t  mem_cc;
static volatile uint8_t  mem_ts; /* 0 auto/VFO, 1 TS1, 2 TS2 */
static volatile uint8_t  mem_priv;
static volatile uint8_t  mem_bp_key;

void dmr_set_mem_cfg(uint32_t tg, uint8_t cc, uint8_t ts, uint8_t priv, uint8_t bp_key)
{
    mem_tg = tg;
    mem_cc = cc & 15u;
    mem_ts = ts <= 2 ? ts : 0;
    mem_priv = priv ? 1 : 0;
    mem_bp_key = bp_key;
    mem_ovr = 1;
}

void dmr_clear_mem_cfg(void)
{
    mem_ovr = 0;
    mem_ts = 0;
    mem_bp_key = 0;
}

uint8_t dmr_active_bp_key(void)
{
    return mem_ovr ? mem_bp_key : 0;
}

int dmr_tx_timeslot(void)
{
    if (mem_ovr && mem_ts >= 1 && mem_ts <= 2)
        return mem_ts - 1;
    struct settings s;
    settings_get(&s);
    return s.dmr_tx_ts ? 1 : 0;
}

int dmr_tx_cc(void)
{
    if (mem_ovr)
        return (int)(mem_cc & 15u);
    struct settings s;
    settings_get(&s);
    return (int)(s.dmr_tx_cc ? (s.dmr_tx_cc - 1) & 15 : 1);
}

#define TX_SRC  tx_src
#define TX_DST  tx_dst
#define TX_CC   tx_cc
#define WAKEUP_BURSTS 1                 /* OpenDMR RMO: 1 single CSBK 0x38 burst per wake attempt */
#define VOICE_HEADERS 3                 /* simplex DMO headers; repeater uses 1 (ETSI §5.1.2.2) */
#define PERIOD 288              /* symbols: two slots, 60 ms */
#define GUARD  12               /* simplex: 12 symbols before burst */
#define REP_GUARD 6             /* repeater: 6 + 132 + 6 = 144 symbols (30 ms slot, ETSI §10.2.3.1) */
#define QN 12                   /* AMBE frames queued at most */

static struct txmod mod;
static uint8_t burst[DMR_BURST_BYTES];  /* the burst being sent */
static int sym_i;               /* its period's next symbol, 0 .. PERIOD - 1 */
static int seq;                 /* bursts made: headers, then voice A .. F */
static int ending, done;        /* tx_stop() asked; the terminator sent */
static int term;                /* the burst is the terminator */
static uint8_t lc[9], frags[4][4], silence[9];
static ambe_encoder enc;
static int16_t pcm[AMBE_N];
static int nin;
static uint8_t queue[QN][9];
static int q_rd, q_n;

static void queue_next(uint8_t *out)
{
    if (!q_n) {
        memcpy(out, silence, 9);
        if (!ending)                    /* the end's silence is no underrun */
            dmr_stats.underruns++;
        return;
    }
    memcpy(out, queue[q_rd], 9);
    q_rd = (q_rd + 1) % QN;
    q_n--;
}

/* the next burst: CSBK wake-up (rep==2), voice LC header, voice A..F, or terminator */
static void make_burst(void)
{
    if (term) {                         /* the terminator was sent */
        done = 1;
        return;
    }
    if (tx_rep == 2) {                  /* ETSI TS 102 361-2 BS Outbound Activation (CSBKO 0x38) */
        if (seq >= WAKEUP_BURSTS) {
            done = 1;
            return;
        }
        uint8_t d[10] = {
            0xB8, 0x00, 0x00, 0x00,
            0xFF, 0xFF, 0xFF,
            (uint8_t)(TX_SRC >> 16), (uint8_t)(TX_SRC >> 8), (uint8_t)TX_SRC,
        };
        uint8_t full[12];

        dmr_crc_ccitt_make(d, DMR_MASK_CSBK, full);
        dmr_burst_data(burst, full, TX_CC, DMR_DT_CSBK, DMR_SYNC_MS_DATA);
        seq++;
        dmr_stats.tx_bursts++;
        return;
    }
    int hdrs = tx_rep == 1 ? 1 : VOICE_HEADERS;

    if (ending && seq >= hdrs && (seq - hdrs) % 6 == 0 && !q_n) {
        uint8_t full[12];               /* a superframe over, nothing queued: the end */

        dmr_full_lc_make(lc, DMR_MASK_TERMINATOR_LC, full);
        dmr_burst_data(burst, full, TX_CC, DMR_DT_TERMINATOR_LC, DMR_SYNC_MS_DATA);
        term = 1;
        return;
    }
    if (seq < hdrs) {
        uint8_t full[12];

        dmr_full_lc_make(lc, DMR_MASK_VOICE_LC_HEADER, full);
        dmr_burst_data(burst, full, TX_CC, DMR_DT_VOICE_LC_HEADER, DMR_SYNC_MS_DATA);
    } else {
        uint8_t ambe[3][DMR_AMBE_BYTES];
        int v = (seq - hdrs) % 6;

        for (int f = 0; f < 3; f++)
            queue_next(ambe[f]);
        if (v == 0) {
            dmr_burst_voice_sync(burst, ambe, DMR_SYNC_MS_VOICE);
        } else if (v < 5) {
            static const uint8_t lcss[4] = { DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST };

            dmr_burst_voice_emb(burst, ambe, TX_CC, 0, lcss[v - 1], frags[v - 1]);
        } else {
            static const uint8_t null_frag[4];

            dmr_burst_voice_emb(burst, ambe, TX_CC, 0, DMR_LCSS_SINGLE, null_frag);
        }
        dmr_stats.tx_bursts++;
    }
    seq++;
}

/* the next symbol for txmod: dibit 01 +3, 00 +1, 10 -1, 11 -3; 0 outside
 * the burst */
static float next_symbol(void)
{
    static const float level[4] = { 1.0f, 3.0f, -1.0f, -3.0f };
    int guard = tx_rep ? REP_GUARD : GUARD;
    int i = sym_i, k = i - guard;

    if (done)
        return 0.0f;
    if (++sym_i == PERIOD) {
        sym_i = 0;
        make_burst();
    } else if (tx_rep == 2 && seq >= WAKEUP_BURSTS && sym_i >= 156) {
        /* CSBK wake-up: finish right after the 1.5 ms SHARC ramp-down (sym 143..150)
         * so the radio switches back to RX fast to catch the repeater's first BS burst */
        done = 1;
    }
    if (k < 0 || k >= 132)
        return 0.0f;
    return level[(burst[k >> 2] >> (6 - 2 * (k & 3))) & 3];
}

static void dmr_tx_start(void)
{
    struct settings s;

    settings_get(&s);
    tx_src = s.dmr_id;
    tx_rep = dmr_tx_repeater;
    if (mem_ovr) {
        tx_dst = mem_tg ? mem_tg : (s.dmr_tx_tg ? s.dmr_tx_tg : 91u);
        tx_cc = mem_cc & 15u;
        tx_priv = mem_priv;
        tx_bp = mem_bp_key;
    } else {
        tx_dst = s.dmr_tx_tg ? s.dmr_tx_tg : 91u;
        tx_cc = (uint8_t)(s.dmr_tx_cc ? (s.dmr_tx_cc - 1) & 15 : 1);
        tx_priv = s.dmr_tx_priv ? 1 : 0;
        tx_bp = 0;                      /* Basic Privacy is per-channel only */
    }
    int16_t zero[AMBE_N];

    txmod_rrc(&mod, RATE, 4800, 0.2f, 648.0f);
    /* ETSI Service Options bit 6 (0x40) signals MotoTRBO Basic Privacy */
    dmr_lc_make(lc, tx_priv ? DMR_FLCO_UNIT : DMR_FLCO_GROUP, tx_bp ? 0x40 : 0, TX_DST, TX_SRC);
    dmr_emb_lc_make(lc, frags);
    ambe_enc_init(&enc);
    memset(zero, 0, sizeof zero);
    for (int i = 0; i <= AMBE_ENC_DELAY; i++)   /* a silent frame, for underruns */
        ambe_enc_frame(&enc, zero, silence);
    if (tx_bp)
        ambe_dmr_bp_frame9(tx_bp, silence);
    ambe_enc_init(&enc);
    nin = 0;
    q_rd = q_n = 0;
    seq = 0;
    sym_i = 0;
    ending = done = term = 0;
    make_burst();
    dmr_stats.tx_starts++;
}

static void dmr_tx_stop(void)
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
            if (tx_bp)
                ambe_dmr_bp_frame9(tx_bp, f);
            memcpy(queue[(q_rd + q_n) % QN], f, 9);
            q_n++;
        }
    }
}

static int dmr_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    int a = mic < 0 ? -mic : mic;

    if (a > dmr_stats.tx_peak)
        dmr_stats.tx_peak = a;
    if (!ending && tx_rep != 2)         /* wake-up CSBK or post-stop: no voice encoding */
        encode(mic);
    for (int i = 0; i < LINK_TX_PER; i++) {
        /* RRC TXMOD_SPAN=8 adds +4 symbol group delay: symbols 0..131 fed at
         * sym_i 6..137 emerge centered at sym_i 10..141. Gate ON at sym_i 3
         * (1.5 ms SHARC ramp finishes at sym 10.2) and OFF at sym_i 143
         * (ramp finishes at sym 150.2, well clear of the other timeslot). */
        int active_slot = !tx_rep || !dmr_tx_tdma_gate || (!done && sym_i >= 3 && sym_i < 143);
        float hz = txmod_sample(&mod, next_symbol);

        if (!active_slot) {
            /* DMR TDMA repeater mode: sentinel -32768 tells SHARC to ramp RF to 0 */
            out[i] = (int16_t)-32768;
        } else {
            int d = (int)(hz * (32767.0f / LINK_DEV_FULL));

            out[i] = (int16_t)(d > 32767 ? 32767 : d < -32767 ? -32767 : d);
        }
    }
    return !done;
}

const struct dv_mode dv_dmr = {
    "DMR", dmr_rx_start, dmr_rx_samples, dmr_tx_start, dmr_tx_sample, dmr_tx_stop
};
