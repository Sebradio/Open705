/* The AM receive machine (rx.h).

   The passband [lo, hi] is about the carrier (-w/2 .. w/2), or moved
   off it by the PBT (the 71 word). The IQ is shifted down by its middle
   fc, low-passed to half its width; its magnitude, which no shift
   changes, is the envelope: the carrier and the audio on it.
   A DC blocker (a high-pass at about 30 Hz) takes the carrier out; the
   AGC, on the envelope, keeps the level whatever the carrier.

       z --> x e^(-j 2 pi fc n / FS) --> low-pass (hi - lo) / 2 --> |y|
           --> DC blocker --> x AGC gain */

#include "rx.h"
#include "filt.h"

#define K_DC 0.996f             /* DC blocker pole: about 30 Hz */

static struct lp lp_i, lp_q;
static struct nco down;         /* e^(-j 2 pi fc n) */
static float e1, h;             /* the envelope's last value; the blocker */
static float pwr;

static void am_reset(const struct rx_setup *s)
{
  float bw = s->hi - s->lo;

  lp_design_shape(&lp_i, bw > 0.0f ? 0.5f * bw : 3000.0f, (int)s->shape);
  nco_set(&down, bw > 0.0f ? -0.5f * (s->lo + s->hi) : 0.0f);
  lp_copy(&lp_q, &lp_i);
  agc_reset(s->agc_s);
  e1 = h = pwr = 0.0f;
}

static float am_frame(const struct rx_frame *f)
{
  float x, y, a, b, e;

  rx_iq(f, &x, &y);
  a = lp_run(&lp_i, x * down.c - y * down.s);
  b = lp_run(&lp_q, x * down.s + y * down.c);
  nco_step(&down);
  pwr = a * a + b * b;
  e = sqrt_(pwr);
  h = e - e1 + K_DC * h;
  e1 = e;
  return h * agc_gain(e);
}

static float am_power(void)
{
  return pwr;
}

const struct rx_machine rx_am = { "AM", am_reset, am_frame, am_power };
