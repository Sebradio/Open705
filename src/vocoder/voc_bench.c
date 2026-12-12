/* The vocoder's self-test and timing, the same C on the radio (console
 * "voc bench") and on the PC (src/tests/voc_bench_pc.c): a made-up voice
 * through the AMBE+2 encoder, its frames through the decoder. The CRCs of
 * the frames and of the decoded sound must be the same on both: the ARM
 * then computes what was measured on the PC (PESQ). */
#include <string.h>

#include "ambe.h"
#include "vmath.h"
#include "voc_bench.h"

/* CRC-32 (zlib's), bit by bit: no table, nothing to share with lib.c */
static uint32_t crc_more(uint32_t crc, const void *data, unsigned n)
{
    const uint8_t *p = data;

    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

/* Frame k of the test voice, 8 kHz: a vowel whose pitch glides between 90
 * and 260 Hz (harmonics under three formants), a noise burst every 25th
 * frame, a silent frame every 40th. The noise is an LCG, the rest vm_sin:
 * the same samples on every machine. */
struct synth {
    float phase;
    uint32_t rng;
};

static void synth_frame(struct synth *s, long k, int16_t out[AMBE_N])
{
    static const float formant[3] = { 700.0f, 1200.0f, 2500.0f };

    for (int n = 0; n < AMBE_N; n++) {
        long t = k * AMBE_N + n;
        float x = 0.0f;

        if (k % 40 == 39) {
            x = 0.0f;
        } else if (k % 25 == 24) {
            s->rng = s->rng * 1664525u + 1013904223u;
            x = (float)(int32_t)s->rng * (3000.0f / 2147483648.0f);
        } else {
            /* the pitch: a triangle 90 .. 260 Hz, 3 s a period */
            float u = (float)(t % 24000) / 12000.0f;
            float f0 = 90.0f + 170.0f * (u < 1.0f ? u : 2.0f - u);

            s->phase += 2.0f * VM_PI * f0 / 8000.0f;
            if (s->phase > 2.0f * VM_PI)
                s->phase -= 2.0f * VM_PI;
            for (int h = 1; h * f0 < 3800.0f; h++) {
                float f = h * f0, a = 0.0f;

                for (int i = 0; i < 3; i++) {
                    float d = (f - formant[i]) / 150.0f;

                    a += 1.0f / (1.0f + d * d) / (float)(i + 1);
                }
                x += 2500.0f * a * vm_sin(h * s->phase);
            }
        }
        if (x > 32767.0f)
            x = 32767.0f;
        if (x < -32768.0f)
            x = -32768.0f;
        out[n] = (int16_t)x;
    }
}

static ambe_encoder enc;
static ambe_decoder dec;

void voc_bench(int frames, voc_ticks_fn ticks, struct voc_bench_result *r)
{
    struct synth s = { 0.0f, 12345u };
    int16_t pcm[AMBE_N];
    uint8_t bits[9];

    memset(r, 0, sizeof *r);
    ambe_enc_init(&enc);
    ambe_dec_init(&dec);
    for (long k = 0; k < frames + AMBE_ENC_DELAY; k++) {
        uint32_t t0, t1;
        int got;

        if (k < frames)
            synth_frame(&s, k, pcm);
        else
            memset(pcm, 0, sizeof pcm);
        t0 = ticks();
        got = ambe_enc_frame(&enc, pcm, bits);
        t1 = ticks() - t0;
        r->enc_total += t1;
        if (t1 > r->enc_max)
            r->enc_max = t1;
        if (!got)
            continue;
        r->frames++;
        r->crc_bits = crc_more(r->crc_bits, bits, 9);
        t0 = ticks();
        ambe_dec_frame(&dec, bits, pcm);
        t1 = ticks() - t0;
        r->dec_total += t1;
        if (t1 > r->dec_max)
            r->dec_max = t1;
        r->crc_pcm = crc_more(r->crc_pcm, pcm, sizeof pcm);
    }
}
