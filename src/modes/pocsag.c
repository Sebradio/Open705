/* POCSAG 512 / 1200 / 2400 baud receiver (pocsag.h, modes.h dv_pocsag).
 *
 * Runs 3 lightweight simultaneous FSK slicers (512, 1200, 2400 baud) on the
 * 24 kHz FM discriminator stream so no manual baud selection is needed,
 * auto-detecting both normal and inverted FSK polarity, with full BCH(31,21)
 * + even-parity single-bit error correction.
 *
 * Per user requirement: strictly filters and stores ONLY clear alphanumeric
 * messages (dropping raw numeric, tone-only, binary or garbled frames). */
#include <stddef.h>
#include "lib.h"
#include "board.h"
#include "modes.h"
#include "pocsag.h"
#include "dv_call.h"

#define POCSAG_SYNC     0x7CD215D8u
#define POCSAG_IDLE     0x7A89C197u
#define POCSAG_SYNC_INV (~POCSAG_SYNC)

struct pocsag_stats pocsag_stats;

/* ---- thread-safe clear alphanumeric message ring ---- */
static struct pocsag_msg msg_ring[POCSAG_LOG_MAX];
static volatile uint32_t msg_wr;
static volatile uint32_t msg_seq;

int pocsag_msg_count(void)
{
    uint32_t w = msg_wr;
    return w > POCSAG_LOG_MAX ? POCSAG_LOG_MAX : (int)w;
}

uint32_t pocsag_msg_seq(void)
{
    return msg_seq;
}

int pocsag_msg_get(int newest_idx, struct pocsag_msg *out)
{
    uint32_t w = msg_wr;
    int cnt = w > POCSAG_LOG_MAX ? POCSAG_LOG_MAX : (int)w;

    if (!out || newest_idx < 0 || newest_idx >= cnt)
        return 0;
    uint32_t idx = (w - 1u - (uint32_t)newest_idx) % POCSAG_LOG_MAX;
    *out = msg_ring[idx];
    return 1;
}

void pocsag_msg_clear(void)
{
    msg_wr = 0;
    msg_seq++;
}

/* ---- BCH(31,21) + even parity error correction ---- */
static uint32_t bch_syndrome(uint32_t cw)
{
    uint32_t r = cw >> 1;               /* bits 31..1 -> 30..0 */
    const uint32_t poly = 0x769u;       /* x^10 + x^9 + x^8 + x^6 + x^5 + x^3 + 1 */

    for (int i = 20; i >= 0; i--)
        if (r & (1u << (i + 10)))
            r ^= poly << i;
    return r & 0x3FFu;
}

static int parity32(uint32_t x)
{
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return (int)(x & 1u);
}

static int bch_fix(uint32_t *cw)
{
    uint32_t w = *cw;
    uint32_t syn = bch_syndrome(w);

    if (syn == 0 && parity32(w) == 0)
        return 1;
    /* Try single-bit error correction across all 32 bits */
    for (int b = 0; b < 32; b++) {
        uint32_t cand = w ^ (1u << b);
        if (bch_syndrome(cand) == 0 && parity32(cand) == 0) {
            *cw = cand;
            return 1;
        }
    }
    /* Try double-bit error correction (BCH(31,21) + parity has d_min = 6) */
    for (int b1 = 0; b1 < 31; b1++) {
        uint32_t c1 = w ^ (1u << b1);
        for (int b2 = b1 + 1; b2 < 32; b2++) {
            uint32_t cand = c1 ^ (1u << b2);
            if (bch_syndrome(cand) == 0 && parity32(cand) == 0) {
                *cw = cand;
                return 1;
            }
        }
    }
    return 0;
}

static int popcnt32(uint32_t x)
{
    int c = 0;
    while (x) {
        x &= x - 1u;
        c++;
    }
    return c;
}

/* Check if a decoded 7-bit string is truly clear alphanumeric text */
static int is_clear_alnum(const char *s, int len)
{
    int printable = 0, letters = 0;

    if (len < 3)
        return 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 0x20 && c <= 0x7E) {
            printable++;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
                letters++;
        }
    }
    /* Require >= 85% printable ASCII and at least 2 real letters (filters out raw numeric/binary) */
    return letters >= 2 && printable * 100 >= len * 85;
}

static void push_alpha_msg(uint32_t ric, uint16_t baud, uint8_t func, const char *raw, int len)
{
    char clean[POCSAG_TXT_MAX];
    int out = 0, last_sp = 1;

    for (int i = 0; i < len && out < POCSAG_TXT_MAX - 1; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (c == '\r' || c == '\n' || c == '\t')
            c = ' ';
        if (c < 0x20 || c > 0x7E)
            continue;
        if (c == ' ') {
            if (last_sp)
                continue;
            last_sp = 1;
        } else {
            last_sp = 0;
        }
        clean[out++] = (char)c;
    }
    while (out > 0 && clean[out - 1] == ' ')
        out--;
    clean[out] = 0;

    if (!is_clear_alnum(clean, out)) {
        pocsag_stats.msgs_dropped++;
        return;
    }
    uint32_t idx = msg_wr % POCSAG_LOG_MAX;
    msg_ring[idx].ric = ric;
    msg_ring[idx].baud = baud;
    msg_ring[idx].func = func;
    msg_ring[idx].tick_ms = ticks() / TICKS_PER_MS;
    memcpy(msg_ring[idx].text, clean, (size_t)(out + 1));
    msg_wr++;
    msg_seq++;
    pocsag_stats.msgs_alpha++;
}

/* ---- per-baudrate POCSAG decoder instance (512, 1200, 2400) ---- */
struct pocsag_ch {
    uint16_t baud;
    float    spb;                       /* samples per bit at 24 kHz */
    float    phase;                     /* fractional bit clock 0..spb */
    float    lpf1, lpf2;                /* 2-pole cascaded bit LPF */
    float    hi, lo;                    /* adaptive peak/trough slicer bounds */
    float    lpf_a;
    int      prev_bit;
    uint32_t shreg;                     /* 32-bit shift register */
    int      synced;
    int      inv;                       /* 1 if FSK polarity is inverted */
    int      bit_cnt;                   /* 0..31 inside codeword */
    int      word_idx;                  /* 0..15 inside batch (16 = expect sync) */
    int      bad_batch;
    /* active message assembly */
    int      in_msg;
    uint32_t cur_ric;
    uint8_t  cur_func;
    uint32_t acc;                       /* 7-bit ASCII bit accumulator */
    int      acc_bits;
    char     buf[POCSAG_TXT_MAX + 8];
    int      buf_len;
};

static struct pocsag_ch ch[3];

static void flush_msg(struct pocsag_ch *p)
{
    if (p->in_msg) {
        if (p->buf_len > 0)
            push_alpha_msg(p->cur_ric, p->baud, p->cur_func, p->buf, p->buf_len);
        p->in_msg = 0;
        p->buf_len = 0;
        p->acc = 0;
        p->acc_bits = 0;
    }
}

static void handle_word(struct pocsag_ch *p, uint32_t cw)
{
    if (p->inv)
        cw = ~cw;
    if (p->word_idx == 16) {
        /* Expect sync codeword at start of next batch (allow up to 3 bit errors) */
        if (popcnt32(cw ^ POCSAG_SYNC) <= 3) {
            p->word_idx = 0;
            p->bad_batch = 0;
            pocsag_stats.syncs++;
        } else if (++p->bad_batch >= 2) {
            flush_msg(p);
            p->synced = 0;
        } else {
            p->word_idx = 0;
        }
        return;
    }
    int frame = p->word_idx >> 1;       /* 0..7 */
    p->word_idx++;

    if (!bch_fix(&cw)) {
        pocsag_stats.bad_bch++;
        /* Preserve 7-bit character alignment across the unrecoverable 20-bit word */
        if (p->in_msg) {
            p->acc_bits = (p->acc_bits + 20) % 7;
            p->acc = 0;
        }
        return;
    }
    pocsag_stats.words++;
    if (cw == POCSAG_IDLE) {
        flush_msg(p);
        return;
    }
    if ((cw & 0x80000000u) == 0) {
        /* Address codeword: bits 30..13 = 18 MSBs of RIC, frame = 3 LSBs, bits 12..11 = func */
        flush_msg(p);
        p->cur_ric = (((cw >> 13) & 0x3FFFFu) << 3) | (uint32_t)frame;
        p->cur_func = (uint8_t)((cw >> 11) & 3u);
        p->in_msg = 1;
        p->buf_len = 0;
        p->acc = 0;
        p->acc_bits = 0;
    } else if (p->in_msg) {
        /* Message codeword: 20 payload bits (bits 30..11), packed LSB-first into 7-bit ASCII */
        uint32_t payload = (cw >> 11) & 0xFFFFFu;
        for (int b = 19; b >= 0; b--) {
            uint32_t bit = (payload >> b) & 1u;
            p->acc |= bit << p->acc_bits;
            if (++p->acc_bits == 7) {
                char c = (char)(p->acc & 0x7Fu);
                if (c != 0x04 && c != 0x00 && p->buf_len < POCSAG_TXT_MAX)
                    p->buf[p->buf_len++] = c;
                p->acc = 0;
                p->acc_bits = 0;
            }
        }
    }
}

static void feed_bit(struct pocsag_ch *p, int bit)
{
    p->shreg = (p->shreg << 1) | (uint32_t)(bit & 1);
    if (!p->synced) {
        if (popcnt32(p->shreg ^ POCSAG_SYNC) <= 2) {
            p->synced = 1;
            p->inv = 0;
            p->bit_cnt = 0;
            p->word_idx = 0;
            p->bad_batch = 0;
            pocsag_stats.syncs++;
        } else if (popcnt32(p->shreg ^ POCSAG_SYNC_INV) <= 2) {
            p->synced = 1;
            p->inv = 1;
            p->bit_cnt = 0;
            p->word_idx = 0;
            p->bad_batch = 0;
            pocsag_stats.syncs++;
        }
        return;
    }
    if (++p->bit_cnt >= 32) {
        p->bit_cnt = 0;
        handle_word(p, p->shreg);
    }
}

static void ch_init(struct pocsag_ch *p, uint16_t baud)
{
    memset(p, 0, sizeof *p);
    p->baud = baud;
    p->spb = (float)LINK_RATE / (float)baud;
    /* 2-pole cascaded LPF tuned for clean eye opening at 24 kHz */
    p->lpf_a = (baud == 512) ? 0.16f : (baud == 1200) ? 0.34f : 0.58f;
}

static void pocsag_rx_start(void)
{
    ch_init(&ch[0], 512);
    ch_init(&ch[1], 1200);
    ch_init(&ch[2], 2400);
}

static void pocsag_rx_samples(const int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        float s = (float)x[i];

        for (int k = 0; k < 3; k++) {
            struct pocsag_ch *p = &ch[k];
            p->lpf1 += p->lpf_a * (s - p->lpf1);
            p->lpf2 += p->lpf_a * (p->lpf1 - p->lpf2);
            float v = p->lpf2;

            /* Fast-attack / slow-decay adaptive peak/trough slicer handles DC/freq offsets */
            if (v > p->hi)
                p->hi += 0.04f * (v - p->hi);
            else
                p->hi += 0.00025f * (v - p->hi);
            if (v < p->lo)
                p->lo += 0.04f * (v - p->lo);
            else
                p->lo += 0.00025f * (v - p->lo);

            float thr = 0.5f * (p->hi + p->lo);
            int bit = v >= thr ? 1 : 0;

            /* Clamped symmetrical edge-aligned clock recovery (immune to bounce jumps) */
            if (bit != p->prev_bit) {
                float err = 0.5f * p->spb - p->phase;
                float lim = 0.30f * p->spb;
                if (err > lim)  err = lim;
                if (err < -lim) err = -lim;
                p->prev_bit = bit;
                p->phase += 0.18f * err;
            }
            p->phase += 1.0f;
            if (p->phase >= p->spb) {
                p->phase -= p->spb;
                feed_bit(p, bit);
            }
        }
    }
}

static void pocsag_tx_start(void) {}
static int  pocsag_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    (void)mic;
    memset(out, 0, LINK_TX_PER * sizeof out[0]);
    return 0;
}
static void pocsag_tx_stop(void) {}

const struct dv_mode dv_pocsag = {
    "POCSAG", pocsag_rx_start, pocsag_rx_samples, pocsag_tx_start, pocsag_tx_sample, pocsag_tx_stop
};
