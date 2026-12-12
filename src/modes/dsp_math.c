/* The SHARC program's float helpers (dsp/filt.c, dsp/fmath.c), the same
 * code, for what the ARM took over from it (modes/: the M17 transmitter's
 * decimator, txmod.c, c2enc.c): the same results as on the SHARC. */
#include "dsp_math.h"

#define PI 3.14159265f

static const float proto[LP_NBQ][3] = {        /* z0, p1, p0 */
  { 1.760005996f, 0.529910839f, 0.133505753f },
  { 2.207976672f, 0.367644763f, 0.475036655f },
  { 4.225032151f, 0.187412049f, 0.826059218f },
  { 30.382475048f, 0.054690926f, 1.008610561f },
};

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
    float z0 = proto[k][0], p1 = proto[k][1], p0 = proto[k][2];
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

/* log2: a cubic on the mantissa, error < 0.0014 (dsp/fmath.c) */
float log2f_(float x)
{
  union { float f; int i; } u;
  float m;
  int e;

  u.f = x;
  e = ((u.i >> 23) & 0xFF) - 127;
  u.i = (u.i & 0x007FFFFF) | 0x3F800000;
  m = u.f;
  /* log2 on [1, 2): a least-squares cubic, error < 0.0014 */
  return (float)e + ((0.153924649f * m - 1.029558393f) * m + 3.010850996f) * m
                  - 2.133886631f;
}
