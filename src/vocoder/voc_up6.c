/* The vocoders' 8 kHz sound to the 48 kHz the DSP plays: a polyphase
 * interpolator, 6 phases of 12 taps (a 72-tap low-pass at 3.6 kHz,
 * windowed sinc, Blackman window). Each phase's taps are scaled to sum to
 * 1, so a steady level stays the same. */
#include <string.h>

#include "vmath.h"
#include "voc_up6.h"

static float h[UP6][UP6_TAPS];          /* h[p][i]: the prototype's tap p + 6 i */
static int h_ready;

static void design(void)
{
    const int n = UP6 * UP6_TAPS;
    const float wc = 3600.0f / 4000.0f; /* the cut-off, of the input's Nyquist */

    for (int k = 0; k < n; k++) {
        float t = ((float)k - (n - 1) / 2.0f) / UP6;    /* in input samples */
        float x = VM_PI * wc * t;
        float s = x == 0.0f ? 1.0f : vm_sin(x) / x;
        float u = 2.0f * VM_PI * k / (n - 1);
        float win = 0.42f - 0.5f * vm_cos(u) + 0.08f * vm_cos(2.0f * u);

        h[k % UP6][k / UP6] = wc * s * win;
    }
    for (int p = 0; p < UP6; p++) {
        float sum = 0.0f;

        for (int i = 0; i < UP6_TAPS; i++)
            sum += h[p][i];
        for (int i = 0; i < UP6_TAPS; i++)
            h[p][i] /= sum;
    }
    h_ready = 1;
}

void voc_up6_init(struct voc_up6 *u)
{
    if (!h_ready)
        design();
    memset(u, 0, sizeof *u);
}

void voc_up6(struct voc_up6 *u, const int16_t *in, int n, int16_t *out)
{
    for (int j = 0; j < n; j++) {
        /* the newest input first */
        memmove(&u->x[1], &u->x[0], (UP6_TAPS - 1) * sizeof u->x[0]);
        u->x[0] = in[j];
        for (int p = 0; p < UP6; p++) {
            float y = 0.0f;

            for (int i = 0; i < UP6_TAPS; i++)
                y += u->x[i] * h[p][i];
            if (y > 32767.0f)
                y = 32767.0f;
            if (y < -32768.0f)
                y = -32768.0f;
            *out++ = (int16_t)y;
        }
    }
}
