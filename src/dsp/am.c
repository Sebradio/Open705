/* The AM receive machine (rx.h).

   The passband is about the carrier: the 20 word gives -hi .. +hi (AM
   FIL1 4.5 kHz, FIL2 3 kHz, FIL3 1.5 kHz each side). The IQ is low-passed
   to hi, its magnitude is the envelope: the carrier and the audio on it.
   A DC blocker (a high-pass at about 30 Hz) takes the carrier out; the
   AGC, on the envelope, keeps the level whatever the carrier.

       z --> low-pass hi --> |y| --> DC blocker --> x AGC gain */

#include "rx.h"
#include "filt.h"

#define K_DC 0.996f             /* DC blocker pole: about 30 Hz */

static struct lp lp_i, lp_q;
static float e1, h;             /* the envelope's last value; the blocker */
static float pwr;

static void am_reset(const struct rx_setup *s)
{
  lp_design_shape(&lp_i, s->hi > 0.0f ? s->hi : 3000.0f, (int)s->shape);
  lp_copy(&lp_q, &lp_i);
  agc_reset(s->agc_s);
  e1 = h = pwr = 0.0f;
}

static float am_frame(const struct rx_frame *f)
{
  float x, y, a, b, e;

  rx_iq(f, &x, &y);
  a = lp_run(&lp_i, x);
  b = lp_run(&lp_q, y);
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
