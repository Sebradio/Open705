/* Filters and oscillators for the receive machines (filt.h).

   The low-pass. The filter words (20, 21) set the passband in steps of
   12.5 Hz, so its cut-off cannot come from a table: lp_design() makes the
   biquads from an analog prototype, the elliptic low-pass of order 8 with
   its cut-off at 1 rad/s,
       scipy.signal.ellip(8, 0.5, 80, 1, analog=True, output='zpk')
   as four sections (s^2 + z0) / (s^2 + p1 s + p0), each zero pair and
   pole pair taken in order of size. The bilinear transform with the
   cut-off prewarped, s = c (1 - 1/z) / (1 + 1/z), c = cot(pi hz / FS),
   gives
       b0 = c^2 + z0,  b1 = 2 z0 - 2 c^2,  b2 = b0
       a0 = c^2 + p1 c + p0,  a1 = 2 p0 - 2 c^2,  a2 = c^2 - p1 c + p0
   and each section is scaled to a gain of 1 at DC (p0 / z0).
   Checked in Python with float32 arithmetic: for cut-offs from 125 Hz
   to 7.5 kHz, flat to 0.1 dB up to 0.95 of the cut-off and at least
   80 dB down from 1.35 of it. */

#include "filt.h"

static const float proto[LP_NBQ][3] = {        /* z0, p1, p0 */
  { 1.760005996f, 0.529910839f, 0.133505753f },
  { 2.207976672f, 0.367644763f, 0.475036655f },
  { 4.225032151f, 0.187412049f, 0.826059218f },
  { 30.382475048f, 0.054690926f, 1.008610561f },
};

/* LP_SOFT's prototype, as proto[] above: the inverse Chebyshev of order 8
   with its 3 dB point at 1 rad/s,
       scipy.signal.cheb2ap(8, 70), scaled by 1 / 0.60206
   no ripple in the passband (rounded shoulders: 0.5 dB down at 0.9 of the
   cut-off), 34 dB down at 1.4 times it and 70 dB from 1.66 times */
static const float soft_proto[LP_NBQ][3] = {    /* z0, p1, p0 */
  { 2.867968156f, 0.315933496f, 1.014484770f },
  { 3.990519526f, 0.999120688f, 1.126586562f },
  { 8.938080597f, 1.772242148f, 1.335249005f },
  { 72.485435487f, 2.405552162f, 1.536478272f },
};

#define PI 3.14159265f

/* Taylor series, |x| <= pi: the terms up to x^13 and x^14 */
float sin_(float x)
{
  float x2 = x * x;

  return x * (1.0f - x2 / 6.0f * (1.0f - x2 / 20.0f * (1.0f - x2 / 42.0f *
         (1.0f - x2 / 72.0f * (1.0f - x2 / 110.0f * (1.0f - x2 / 156.0f))))));
}

float cos_(float x)
{
  float x2 = x * x;

  return 1.0f - x2 / 2.0f * (1.0f - x2 / 12.0f * (1.0f - x2 / 30.0f *
         (1.0f - x2 / 56.0f * (1.0f - x2 / 90.0f * (1.0f - x2 / 132.0f *
         (1.0f - x2 / 182.0f))))));
}

/* atan on [-1, 1]: a minimax polynomial in x^2, error < 1e-5 rad */
static float atan1(float x)
{
  float x2 = x * x;

  return x * (0.99997726f + x2 * (-0.33262347f + x2 * (0.19354346f +
         x2 * (-0.11643287f + x2 * (0.05265332f - x2 * 0.01172120f)))));
}

float atan2_(float y, float x)
{
  float ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, a;

  if (ax == 0.0f && ay == 0.0f)
    return 0.0f;
  if (ay <= ax)
    a = atan1(ay / ax);
  else
    a = 0.5f * PI - atan1(ax / ay);
  if (x < 0)
    a = PI - a;
  return y < 0 ? -a : a;
}

/* Newton's method from a guess by the exponent: 4 steps */
float sqrt_(float x)
{
  union { float f; int i; } u;
  float r;
  int k;

  if (x <= 0.0f)
    return 0.0f;
  u.f = x;
  u.i = (u.i >> 1) + 0x1FC00000;        /* about sqrt(x) */
  r = u.f;
  for (k = 0; k < 4; k++)
    r = 0.5f * (r + x / r);
  return r;
}

void lp_design(struct lp *f, float hz)
{
  lp_design_shape(f, hz, LP_SHARP);
}

void lp_design_shape(struct lp *f, float hz, int shape)
{
  float w, c, c2;
  int k;

  if (hz < 25.0f)
    hz = 25.0f;
  if (hz > 0.45f * FS)
    hz = 0.45f * FS;
  w = PI * hz / FS;
  c = cos_(w) / sin_(w);
  c2 = c * c;
  for (k = 0; k < LP_NBQ; k++) {
    const float *q = shape == LP_SOFT ? soft_proto[k] : proto[k];
    float z0 = q[0], p1 = q[1], p0 = q[2];
    float a0 = c2 + p1 * c + p0;
    float g = p0 / z0 / a0;

    f->c[k][0] = (c2 + z0) * g;
    f->c[k][1] = (2.0f * z0 - 2.0f * c2) * g;
    f->c[k][2] = (c2 + z0) * g;
    f->c[k][3] = (2.0f * p0 - 2.0f * c2) / a0;
    f->c[k][4] = (c2 - p1 * c + p0) / a0;
    f->s1[k] = f->s2[k] = 0.0f;
  }
}

void lp_copy(struct lp *g, const struct lp *f)
{
  int k, j;

  for (k = 0; k < LP_NBQ; k++) {
    for (j = 0; j < 5; j++)
      g->c[k][j] = f->c[k][j];
    g->s1[k] = g->s2[k] = 0.0f;
  }
}

float lp_run(struct lp *f, float x)
{
  int k;

  for (k = 0; k < LP_NBQ; k++) {
    const float *b = f->c[k];
    float y = b[0] * x + f->s1[k];

    f->s1[k] = b[1] * x - b[3] * y + f->s2[k];
    f->s2[k] = b[2] * x - b[4] * y;
    x = y;
  }
  return x;
}

void nco_set(struct nco *o, float hz)
{
  float w = 2.0f * PI * hz / FS;        /* |hz| < FS / 2: |w| < pi */

  o->dc = cos_(w);
  o->ds = sin_(w);
  o->c = 1.0f;
  o->s = 0.0f;
}

/* (c + js)(dc + j ds), then pulled back to |1| (one Newton step for
   1 / |z|, enough as the error stays tiny) */
void nco_step(struct nco *o)
{
  float c = o->c * o->dc - o->s * o->ds;
  float s = o->c * o->ds + o->s * o->dc;
  float g = 1.5f - 0.5f * (c * c + s * s);

  o->c = c * g;
  o->s = s * g;
}
