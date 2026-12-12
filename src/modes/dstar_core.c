/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: D-STAR DV layer 2 (dstar_core.h, dstar/facts.md). Model: dstar/py/dstar.py.
 *
 * Hunting: the frame sync (after 9 bits of the bit sync, 2 bits wrong at most) starts a header, dropped if its
 * P_FCS is wrong; the data sync (1 wrong at most) starts voice frames late. Within voice frames a header needs 25 bits
 * of the bit sync before its frame sync. The header: 660 bits descrambled (x^7 + x^4 + 1, all
 * ones), deinterleaved (24 rows), Viterbi (rate 1/2, K 3), P_FCS (X.25 CRC). Voice frames: 96 bits each, the data
 * sync expected in the slow data of every 21st; 3 missed in a row: lost. The end pattern (bit sync + 15 bits) ends.
 */

#include <string.h>

#include "dstar_core.h"
#include "crc.h"

#define WORK // [IC-705] in ordinary RAM (OpenDMR puts it in its AMBE overlay's)

#define DATA_SYNC   0xAAB468ull       // 24 bits
#define FRAME_SYNC  0x5555557650ull   // 40 bits: the bit sync's last 25 + the frame sync's 15 (hunting: the last 24,
                                      // all the demodulator gives when it locks on it)
#define END_PATTERN 0x5555555509AFull // 47 bits: the bit sync's 32 + 15 (a 0 follows)
#define LOST_MISSES 3

enum { HUNT, HEADER, VOICE };

static const uint8_t SLOW_PN[3] = {0x70, 0x4F, 0x93}; // the scrambler's first 24 bits, bytes LSB first

// [IC-705] in 32-bit halves with a SWAR popcount (inc/stdint.h): 64-bit arithmetic is a library call on the SHARC,
// and this runs a few times a bit
static int errors(uint64_t sh, uint64_t pattern, int n)
{
    uint32_t lo = (uint32_t)sh ^ (uint32_t)pattern;
    if (n < 32) { // most calls (n 24): the high half not shifted out at all (a 64-bit shift is a library call)
        return __builtin_popcount(lo & ((1u << n) - 1));
    }
    uint32_t hi = (uint32_t)(sh >> 32) ^ (uint32_t)(pattern >> 32);
    hi &= (1u << (n - 32)) - 1; // n is at most 47
    return __builtin_popcount(lo) + __builtin_popcount(hi);
}

static inline int get_bit(const uint8_t *p, int i)
{
    return (p[i >> 3] >> (i & 7)) & 1;
}

static bool fcs_ok(const uint8_t h[DSTAR_HEADER_BYTES])
{
    return crc16(&CRC16_AX25, h, 39) == (uint16_t)(h[39] | (h[40] << 8));
}

void dstar_header_fcs(uint8_t h[DSTAR_HEADER_BYTES])
{
    uint16_t c = crc16(&CRC16_AX25, h, 39);
    h[39] = c & 0xFF; // [IC-705] masked, not cast: uint8_t is 32 bits on the SHARC
    h[40] = ((c >> 8) & 0xFF);
}

// coded bit k is sent at air position air_of(k): row k % 24, column k / 24, the rows sent in order (rows 0 - 11 have
// 28 columns, the others 27: 660 bits)
static int air_of(int k)
{
    int r = k % 24, c = k / 24;
    return (r < 12) ? (r * 28 + c) : (12 * 28 + (r - 12) * 27 + c);
}

static uint8_t pn_next(uint8_t *st)
{
    uint8_t b = (uint8_t)(((*st >> 3) ^ (*st >> 6)) & 1);
    *st = (uint8_t)(((*st << 1) | b) & 0x7F);
    return b;
}

const uint8_t dstar_frame_sync[DSTAR_SYNC_BITS] = {1, 1, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0};
const uint8_t dstar_end_pattern[DSTAR_END_BITS] = {1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0,
                                                   1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1,
                                                   1, 1, 1, 0};

static void field_put(uint8_t *to, const char *s, int n)
{
    int i = 0;
    for (; s && s[i] && (i < n); i++) {
        char c = s[i];
        to[i] = (uint8_t)(((c >= 'a') && (c <= 'z')) ? (c - 'a' + 'A') : c);
    }
    for (; i < n; i++) {
        to[i] = ' ';
    }
}

void dstar_header_make(uint8_t h[DSTAR_HEADER_BYTES], const char *my1, const char *my2, const char *your,
                       const char *rpt1, const char *rpt2)
{
    h[0] = h[1] = h[2] = 0;
    if (rpt1 && rpt1[0] && strncmp(rpt1, "DIRECT", 6)) {
        h[0] = 0x40; // via a repeater (a hotspot too: RPT1 its callsign + module, RPT2 its gateway)
    }
    field_put(&h[DSTAR_H_RPT2], rpt2, 8);
    field_put(&h[DSTAR_H_RPT1], rpt1, 8);
    field_put(&h[DSTAR_H_YOUR], your, 8);
    field_put(&h[DSTAR_H_MY1], my1, 8);
    field_put(&h[DSTAR_H_MY2], my2, 4);
    dstar_header_fcs(h);
}

void dstar_tx_slow_data(const uint8_t h[DSTAR_HEADER_BYTES], const char *msg, uint32_t n, uint8_t out[3])
{
    static const uint8_t SYNC[3] = {0x55, 0x2D, 0x16}; // the data sync, as sent (not scrambled)
    uint32_t k = n % 21;
    if (k == 0) {
        memcpy(out, SYNC, 3);
        return;
    }
    uint8_t blk[6];
    memset(blk, 0x66, sizeof(blk));
    int b = (int)(k - 1) / 2; // the block: frames 1 + 2, 3 + 4, ...
    bool message = msg && msg[0] && !((n / 21) & 1);
    if (message) {
        if (b < 4) {
            blk[0] = (uint8_t)(0x40 | b);
            int len = (int)strlen(msg);
            for (int i = 0; i < 5; i++) {
                int j = 5 * b + i;
                blk[1 + i] = (uint8_t)((j < len) ? msg[j] : ' ');
            }
        }
    } else if (b < 9) { // 41 bytes: 8 blocks of 5, 1 of 1
        int len = (b < 8) ? 5 : 1;
        blk[0] = (uint8_t)(0x50 | len);
        memcpy(&blk[1], &h[5 * b], (size_t)len);
    }
    const uint8_t *half = (k & 1) ? blk : &blk[3];
    for (int i = 0; i < 3; i++) {
        out[i] = half[i] ^ SLOW_PN[i];
    }
}

void dstar_bits_of(const uint8_t *bytes, int n_bytes, uint8_t *bits)
{
    for (int i = 0; i < 8 * n_bytes; i++) {
        bits[i] = (uint8_t)((bytes[i >> 3] >> (i & 7)) & 1);
    }
}

void dstar_header_encode(const uint8_t h[DSTAR_HEADER_BYTES], uint8_t bits[DSTAR_HEADER_BITS])
{
    uint8_t coded[DSTAR_HEADER_BITS];
    int x1 = 0, x2 = 0, k = 0;
    for (int i = 0; i < DSTAR_HEADER_BYTES * 8 + 2; i++) {
        int b = (i < DSTAR_HEADER_BYTES * 8) ? get_bit(h, i) : 0;
        coded[k++] = (uint8_t)(b ^ x1 ^ x2);
        coded[k++] = (uint8_t)(b ^ x2);
        x2 = x1;
        x1 = b;
    }
    for (k = 0; k < DSTAR_HEADER_BITS; k++) {
        bits[air_of(k)] = coded[k];
    }
    uint8_t st = 0x7F;
    for (k = 0; k < DSTAR_HEADER_BITS; k++) {
        bits[k] ^= pn_next(&st);
    }
}

static uint8_t dec[DSTAR_HEADER_BITS / 2] WORK; // the Viterbi's decisions: bit t, state t's predecessor's x2

int dstar_header_decode(const uint8_t *packed660, uint8_t h[DSTAR_HEADER_BYTES], bool *ok)
{
    uint8_t pn[DSTAR_HEADER_BITS / 8 + 1];
    uint8_t st = 0x7F;
    memset(pn, 0, sizeof(pn));
    for (int i = 0; i < DSTAR_HEADER_BITS; i++) {
        pn[i >> 3] |= (uint8_t)(pn_next(&st) << (i & 7));
    }
    // descrambled, in coded order, two bits a step; states (x1 << 1) | x2
    uint16_t metric[4] = {0, 0x3FFF, 0x3FFF, 0x3FFF};
    for (int s = 0; s < DSTAR_HEADER_BITS / 2; s++) {
        int a0 = air_of(2 * s), a1 = air_of(2 * s + 1);
        int r0 = get_bit(packed660, a0) ^ get_bit(pn, a0);
        int r1 = get_bit(packed660, a1) ^ get_bit(pn, a1);
        uint16_t nm[4];
        uint8_t d = 0;
        for (int t = 0; t < 4; t++) {
            int b = t >> 1, x1 = t & 1;
            nm[t] = 0xFFFF;
            for (int x2 = 0; x2 < 2; x2++) { // ties: x2 = 0 kept (the model's order)
                int from = (x1 << 1) | x2;
                uint16_t m = (uint16_t)(metric[from] + (((b ^ x1 ^ x2) != r0) + ((b ^ x2) != r1)));
                if (m < nm[t]) {
                    nm[t] = m;
                    d = (uint8_t)((d & ~(1u << t)) | ((unsigned)x2 << t));
                }
            }
        }
        memcpy(metric, nm, sizeof(metric));
        dec[s] = d;
    }
    // traceback from state 0 (the tail bits are zeros)
    memset(h, 0, DSTAR_HEADER_BYTES);
    int t = 0;
    for (int s = DSTAR_HEADER_BITS / 2 - 1; s >= 0; s--) {
        int b = t >> 1;
        if (s < DSTAR_HEADER_BYTES * 8) {
            h[s >> 3] |= (uint8_t)(b << (s & 7));
        }
        t = ((t & 1) << 1) | ((dec[s] >> t) & 1);
    }
    *ok = fcs_ok(h);
    return metric[0];
}

void dstar_field(const uint8_t *in, int n, char *out)
{
    int len = n;
    while ((len > 0) && ((in[len - 1] == ' ') || (in[len - 1] == 0))) {
        len--;
    }
    for (int i = 0; i < len; i++) {
        out[i] = ((in[i] >= 0x20) && (in[i] < 0x7F)) ? (char)in[i] : '?';
    }
    out[len] = 0;
}

void dstar_rx_reset(dstar_rx *r)
{
    r->state = HUNT;
    r->pos = 0;
    r->misses = 0;
}

void dstar_rx_init(dstar_rx *r)
{
    memset(r, 0, sizeof(*r));
    dstar_rx_reset(r);
}

static void put_bit(dstar_rx *r, int bit)
{
    if (bit) {
        r->buf[r->pos >> 3] |= (uint8_t)(1u << (r->pos & 7));
    } else {
        r->buf[r->pos >> 3] &= (uint8_t)~(1u << (r->pos & 7));
    }
    r->pos++;
}

static void voice_start(dstar_rx *r, int voice_n)
{
    r->state = VOICE;
    r->pos = 0;
    r->voice_n = (uint8_t)voice_n;
    r->misses = 0;
    r->msg_have = 0;
    r->resend_n = 0;
    if (voice_n != 0) {
        r->header_ok = false; // late: the last transmission's header is not this one's
    }
}

// a 6-byte slow data block (frames 1 + 2, 3 + 4, ...): its mini header says what it is
static void slow_block(dstar_rx *r)
{
    const uint8_t *b = r->block;
    int type = b[0] >> 4, n = b[0] & 0x0F;
    if ((type == 0x4) && (n < 4)) { // the message: part n, 5 characters
        memcpy(&r->msg_buf[5 * n], &b[1], 5);
        r->msg_have |= (uint8_t)(1u << n);
        if (r->msg_have == 0x0F) {
            char m[DSTAR_MSG_LEN + 1];
            dstar_field(r->msg_buf, DSTAR_MSG_LEN, m);
            if (strcmp(m, r->msg)) {
                memcpy(r->msg, m, sizeof(m));
                r->msg_new = true;
            }
            r->msg_have = 0;
        }
    } else if ((type == 0x5) && (n >= 1) && (n <= 5)) { // the header resent: n bytes of it
        if (r->resend_n + n <= (int)sizeof(r->resend)) {
            memcpy(&r->resend[r->resend_n], &b[1], (size_t)n);
            r->resend_n = (uint8_t)(r->resend_n + n);
        }
        if (r->resend_n >= DSTAR_HEADER_BYTES) {
            if (fcs_ok(r->resend)) {
                memcpy(r->header, r->resend, DSTAR_HEADER_BYTES);
                r->header_ok = true;
                r->header_resent = true;
                r->resent++;
            }
            r->resend_n = 0;
        }
    }
}

// a voice frame's 96 bits in
static dstar_rx_event_t frame(dstar_rx *r)
{
    memcpy(r->voice, r->buf, 9);
    r->msg_new = false;
    r->header_resent = false;
    r->frames++;
    if ((r->voice_n != 0) && (errors(r->sh, DATA_SYNC, 24) <= 1)) {
        r->voice_n = 0; // the data sync early: frames were lost on the way (a network), counted from here
        r->msg_have = 0;
    }
    if (r->voice_n == 0) {
        memcpy(r->slow, &r->buf[9], 3);
        r->sync_ok = errors(r->sh, DATA_SYNC, 24) <= 2;
        if (r->sync_ok) {
            r->misses = 0;
        } else {
            r->syncs_missed++;
            if (++r->misses >= LOST_MISSES) {
                r->lost++;
                dstar_rx_reset(r);
                return DSTAR_RX_LOST;
            }
        }
        r->resend_n = 0; // a header resent starts after the sync
    } else {
        for (int i = 0; i < 3; i++) {
            r->slow[i] = r->buf[9 + i] ^ SLOW_PN[i];
        }
        memcpy(&r->block[(r->voice_n & 1) ? 0 : 3], r->slow, 3);
        if (!(r->voice_n & 1)) {
            slow_block(r);
        }
    }
    r->pos = 0;
    r->voice_n = (uint8_t)((r->voice_n + 1) % 21);
    return DSTAR_RX_VOICE;
}

dstar_rx_event_t dstar_rx_bit(dstar_rx *r, int bit)
{
    r->sh = (r->sh << 1) | (uint64_t)(bit & 1);
    switch (r->state) {
    case HUNT:
        if (errors(r->sh, FRAME_SYNC, 24) <= 2) {
            r->state = HEADER;
            r->pos = 0;
            r->hunted = true;
        } else if (errors(r->sh, DATA_SYNC, 24) <= 1) {
            r->late_sync_errors = (uint8_t)errors(r->sh, DATA_SYNC, 24);
            voice_start(r, 1);
        }
        return DSTAR_RX_NONE;
    case HEADER:
        put_bit(r, bit);
        if (r->pos < DSTAR_HEADER_BITS) {
            return DSTAR_RX_NONE;
        }
        r->header_metric = (uint16_t)dstar_header_decode(r->buf, r->header, &r->header_ok);
        r->headers++;
        if (!r->header_ok) {
            r->headers_bad++;
            if (r->hunted) { // found by its short sync only: likely not one
                dstar_rx_reset(r);
                return DSTAR_RX_NONE;
            }
        }
        voice_start(r, 0);
        return DSTAR_RX_HEADER;
    default:
        if (errors(r->sh, END_PATTERN, 47) <= 3) {
            r->ends++;
            dstar_rx_reset(r);
            return DSTAR_RX_END;
        }
        if (errors(r->sh, FRAME_SYNC, 40) <= 2) { // a new header, the last transmission not ended
            r->state = HEADER;
            r->pos = 0;
            r->hunted = false;
            return DSTAR_RX_NONE;
        }
        put_bit(r, bit);
        if (r->pos < DSTAR_FRAME_BITS) {
            // a data sync elsewhere than expected, without errors, after one was missed: the frames slipped
            if ((r->misses > 0) && (errors(r->sh, DATA_SYNC, 24) == 0)) {
                voice_start(r, 1);
            }
            return DSTAR_RX_NONE;
        }
        return frame(r);
    }
}
