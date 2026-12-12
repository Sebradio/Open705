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
 * OpenDMR, service: D-STAR GMSK demodulation (dstar_demod.h). Model: dstar/py/gmsk8k.py.
 */

#include <string.h>

#include "dstar_demod.h"

#define MAX_ERR    2  // bits of a sync wrong at most
#define LOST_SYNCS 3  // superframes (21 voice frames, 420 ms) without a sync: lost
#define DATA_SYNC  0xAAB468u // 101010101011010001101000: the slow data's sync every 21 frames
#define FRAME_SYNC 0x557650u // the bit sync's last 9 bits (010101010) + the frame sync 111011001010000
#define MASK       0xFFFFFFu

// the low pass (cut-off 3.4 kHz at 24 kHz, Hamming window), Q15, its gain 3: OpenDMR's x3 interpolation filter, here
// a plain FIR at 24 kHz ([IC-705]: the input is at 24 kHz already). The gain does no harm: the bits are the samples
// above their running mean.
static const int16_t H[24] = {-158, 23,     399,    798,    525,   -1026, -3198, -3672, 189,  8910,  19522, 26841,
                              26841, 19522, 8910, 189, -3672, -3198, -1026, 525,   798,   399,   23,    -158};

static inline int popcount24(uint32_t v)
{
    return __builtin_popcount(v & MASK);
}

static int match(uint32_t r)
{
    if (popcount24(r ^ DATA_SYNC) <= MAX_ERR) {
        return 1;
    }
    if (popcount24(r ^ FRAME_SYNC) <= MAX_ERR) {
        return 2;
    }
    return 0;
}

void dstar_demod_init(dstar_demod *d, dstar_demod_cb cb, void *ctx)
{
    memset(d, 0, sizeof(*d));
    d->cb = cb;
    d->ctx = ctx;
}

static void out(dstar_demod *d, int bit)
{
    d->bits++;
    d->cb(d->ctx, bit);
}

// the sync seen first at run_n0, 4 samples later: its centre m, the decisions moved there
static void judge(dstar_demod *d)
{
    int k = 0;
    while ((d->run_mask >> k) & 1) {
        k++;
    }
    uint32_t m = d->run_n0 + (uint32_t)((k - 1) / 2);
    uint32_t r = d->reg[m % 5]; // its newest bit is sample m's
    d->judging = false;
    if (!d->locked) {
        for (int i = 23; i >= 0; i--) {
            out(d, (int)((r >> i) & 1));
        }
        d->locked = true;
    } else {
        int32_t from_last = (int32_t)(d->last - m), from_next = (int32_t)(d->next - m);
        if ((from_last > 2) || (from_last < -2)) { // the sync's last bit not decided yet
            if ((from_next > 2) || (from_next < -2)) {
                return; // not where our bits are: ignored
            }
            out(d, (int)(r & 1));
        }
    }
    d->syncs++;
    d->last = m;
    d->next = m + 5;
    d->since_sync = 0;
}

static void sample(dstar_demod *d, int32_t v)
{
    d->dc += v - (d->dc >> 11);
    int b = (v * 2048) > d->dc;
    uint32_t n = d->n;
    uint32_t p = d->ph;
    d->ph = (p == 4) ? 0 : p + 1;
    d->reg[p] = ((d->reg[p] << 1) | (uint32_t)b) & MASK;
    int kind = match(d->reg[p]);
    if (!d->judging) {
        if (kind) {
            d->judging = true;
            d->run_n0 = n;
            d->run_kind = (uint8_t)kind;
            d->run_mask = 1;
        }
    } else if ((n - d->run_n0 < 5) && (kind == d->run_kind)) {
        d->run_mask |= (uint8_t)(1u << (n - d->run_n0));
    }
    if (d->locked && (n == d->next)) {
        out(d, b);
        d->last = n;
        d->next = n + 5;
        if (++d->since_sync > LOST_SYNCS * 21 * 96 + 96) {
            d->locked = false;
            d->lost++;
            d->cb(d->ctx, DSTAR_DEMOD_LOST);
        }
    }
    if (d->judging && (n - d->run_n0 == 4)) {
        judge(d);
    }
    d->n = n + 1;
}

void dstar_demod_samples(dstar_demod *d, const int16_t *x, int count)
{
    for (int i = 0; i < count; i++) {
        /* the history twice over, the newest at pos: 24 in a row without wrapping */
        d->pos = (d->pos == 0) ? 23 : d->pos - 1;
        d->x[d->pos] = d->x[d->pos + 24] = x[i];
        const int16_t *h = &d->x[d->pos];
        int32_t s = 0;
        for (int j = 0; j < 24; j++) {
            s += H[j] * h[j];
        }
        sample(d, s >> 15);
    }
}
