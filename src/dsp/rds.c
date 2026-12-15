/* RDS, the SHARC's part: the 57 kHz subcarrier of the WFM composite
   brought to complex baseband for the ARM, which does the rest
   (ARM: modes/rds.c).

   Only with our FPGA (rx_ours): SPORT4B then carries the whole composite
   at 192 kHz, four samples a 48 kHz frame (wfm.c's composite()).

     composite (192 kHz) --x e^-j2pi 57k t--> 47-tap FIR, /4 --> 48 kHz
       --> 112-tap FIR, /8 --> 6 kHz complex --> the ARM, I and Q words

   - The mixer: 57 / 192 = 19 / 64, so a 64-entry table; the index steps
     19 a sample. No lock to the pilot: the ARM's Costas loop takes the
     carrier's phase and the little offset there is (the station's 57 kHz
     and our sample clock are both crystals).
   - The first FIR is wfm.c's decimating one (flat to 15 kHz, 97 dB down
     from 33 kHz): what folds into the RDS band at 48 kHz comes from 45..51
     kHz off, far in its stop band.
   - The second: flat to 2.4 kHz (0.22 dB; RDS's main lobe is +-2.4 kHz),
     64 dB down from 3.6 kHz (the stereo L-R band ends 4 kHz away, at 53
     kHz). scipy.signal.remez(112, [0, 2400, 3600, 24000], [1, 0],
     weight=[1, 20], fs=48000), summing to 1. Worked out spread over the
     frames, not all on every 8th: each 48 kHz sample is added, with its
     tap, to the 14 outputs still waiting for it (acc[]), 28 products a
     frame; an output goes when it has all 112. (All at once on the 8th
     frame made that frame the SHARC's longest.)
   - The level: the composite's full scale (1.0) is +-192 kHz; RDS's
     usual 2 kHz deviation is 0.0104 of it, 0.0052 after the mixer. K_OUT
     puts that at about 5200 of the 16-bit word's 32767.

   The words go out in slot 0 when nothing else wants it (main.c): tag
   RDS_TAG_I with I, then RDS_TAG_Q with Q, a 16-bit value in bits 23..8,
   12 000 words a second. */

#include "filt.h"
#include "rds.h"
#include "rx.h"

#define PI 3.14159265f
#define K_OUT 1.0e6f
#define D2 8                    /* 48 kHz to 6 kHz */
#define N2 112

static const float h2[N2] = {
  3.977680096e-04f, 1.496911094e-04f, 8.430602017e-05f, -6.850763394e-05f,
  -3.159723215e-04f, -6.497729008e-04f, -1.042383453e-03f, -1.447881000e-03f,
  -1.803765467e-03f, -2.038752729e-03f, -2.083284351e-03f, -1.884124081e-03f,
  -1.412544377e-03f, -6.814460084e-04f, 2.534000709e-04f, 1.291340135e-03f,
  2.295017233e-03f, 3.106545264e-03f, 3.569260879e-03f, 3.553836795e-03f,
  2.983737804e-03f, 1.857142245e-03f, 2.600847366e-04f, -1.633863153e-03f,
  -3.575807431e-03f, -5.270112634e-03f, -6.413777245e-03f, -6.742692850e-03f,
  -6.079577111e-03f, -4.374411359e-03f, -1.731675497e-03f, 1.583233054e-03f,
  5.160686339e-03f, 8.488266626e-03f, 1.101390855e-02f, 1.222297177e-02f,
  1.172098052e-02f, 9.310050980e-03f, 5.046613620e-03f, -7.284170511e-04f,
  -7.395795366e-03f, -1.410208777e-02f, -1.984068013e-02f, -2.356122745e-02f,
  -2.429620194e-02f, -2.128935563e-02f, -1.410892427e-02f, -2.730542190e-03f,
  1.242271953e-02f, 3.049165140e-02f, 5.024383274e-02f, 7.018399649e-02f,
  8.869978262e-02f, 1.042269863e-01f, 1.154147522e-01f, 1.212710203e-01f,
  1.212710203e-01f, 1.154147522e-01f, 1.042269863e-01f, 8.869978262e-02f,
  7.018399649e-02f, 5.024383274e-02f, 3.049165140e-02f, 1.242271953e-02f,
  -2.730542190e-03f, -1.410892427e-02f, -2.128935563e-02f, -2.429620194e-02f,
  -2.356122745e-02f, -1.984068013e-02f, -1.410208777e-02f, -7.395795366e-03f,
  -7.284170511e-04f, 5.046613620e-03f, 9.310050980e-03f, 1.172098052e-02f,
  1.222297177e-02f, 1.101390855e-02f, 8.488266626e-03f, 5.160686339e-03f,
  1.583233054e-03f, -1.731675497e-03f, -4.374411359e-03f, -6.079577111e-03f,
  -6.742692850e-03f, -6.413777245e-03f, -5.270112634e-03f, -3.575807431e-03f,
  -1.633863153e-03f, 2.600847366e-04f, 1.857142245e-03f, 2.983737804e-03f,
  3.553836795e-03f, 3.569260879e-03f, 3.106545264e-03f, 2.295017233e-03f,
  1.291340135e-03f, 2.534000709e-04f, -6.814460084e-04f, -1.412544377e-03f,
  -1.884124081e-03f, -2.083284351e-03f, -2.038752729e-03f, -1.803765467e-03f,
  -1.447881000e-03f, -1.042383453e-03f, -6.497729008e-04f, -3.159723215e-04f,
  -6.850763394e-05f, 8.430602017e-05f, 1.496911094e-04f, 3.977680096e-04f,
};

extern const float wfm_dec[];   /* wfm.c's 47-tap decimating FIR */
#define N1 47

static float tc[64], ts[64];    /* cos, sin of 2 pi k / 64 */
static int ph;                  /* the mixer's index, 0..63 */
static float ri[64], rq[64];    /* the mixed 192 kHz samples, a ring */
static int rp;
#define NACC (N2 / D2)          /* 14 outputs in the making */
static float ai[NACC], aq[NACC];        /* their sums so far, a ring */
static int head, cnt;           /* the oldest; this sample's place 0..7 in its output's 8 */
static int fifo[8];             /* words for the ARM */
static int f_in, f_out;
static int ready;

static int clamp16(float v)
{
  return v > 32767.0f ? 32767 : v < -32767.0f ? -32767 : (int)v;
}

static void put(int w)
{
  if (((f_in + 1) & 7) == f_out)
    return;                     /* full: the ARM's slot was taken; drop */
  fifo[f_in] = w;
  f_in = (f_in + 1) & 7;
}

void rds_reset(void)
{
  int k;

  if (!ready) {
    for (k = 0; k < 64; k++) {   /* filt.c's: |x| <= pi */
      float x = 2.0f * PI * (k < 32 ? k : k - 64) / 64.0f;

      tc[k] = cos_(x);
      ts[k] = sin_(x);
    }
    ready = 1;
  }
  for (k = 0; k < 64; k++)
    ri[k] = rq[k] = 0.0f;
  for (k = 0; k < NACC; k++)
    ai[k] = aq[k] = 0.0f;
  ph = rp = head = cnt = 0;
  f_in = f_out = 0;
}

/* this frame's four composite samples, -1..1, the oldest first */
void rds_input(const float *s)
{
  int k;
  float a, b;

  for (k = 0; k < 4; k++) {
    ri[rp] = s[k] * tc[ph];     /* x e^-j: I = x cos, Q = -x sin */
    rq[rp] = -s[k] * ts[ph];
    rp = (rp + 1) & 63;
    ph = (ph + 19) & 63;
  }
  a = b = 0.0f;                 /* the first FIR on the newest: 48 kHz */
  for (k = 0; k < N1; k++) {
    a += wfm_dec[k] * ri[(rp - 1 - k) & 63];
    b += wfm_dec[k] * rq[(rp - 1 - k) & 63];
  }
  /* the second: this sample is tap (7 - cnt) + 8 j of output j, the
     j-th still waiting (the oldest goes after this sample when cnt = 7) */
  for (k = 0; k < NACC; k++) {
    int t = (D2 - 1 - cnt) + D2 * k, j = head + k;

    if (j >= NACC)
      j -= NACC;
    ai[j] += h2[t] * a;
    aq[j] += h2[t] * b;
  }
  if (++cnt < D2)
    return;
  cnt = 0;
  put(RDS_TAG_I << 24 | (clamp16(ai[head] * K_OUT) & 0xFFFF) << 8);
  put(RDS_TAG_Q << 24 | (clamp16(aq[head] * K_OUT) & 0xFFFF) << 8);
  ai[head] = aq[head] = 0.0f;
  if (++head == NACC)
    head = 0;
}

/* the next word for the ARM, 0 if none */
int rds_word(void)
{
  int w;

  if (f_out == f_in)
    return 0;
  w = fifo[f_out];
  f_out = (f_out + 1) & 7;
  return w;
}
