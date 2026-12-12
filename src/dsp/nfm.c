/* The FM receive machine (rx.h): narrow FM, 5 kHz deviation (FM-N 2.5).

   The 21 word's passband (FIL1 15 kHz, FIL2 10, FIL3 7 wide) sets the
   low-pass on the IQ, to half of it. The frequency is the phase step from
   one sample to the next, the angle of y[n] conj(y[n-1]): radians per
   sample, 2 pi 5000 / 48000 = 0.654 at 5 kHz deviation. Then
   - the audio low-pass at 3 kHz (speech: the rest is noise),
   - a de-emphasis of 750 us (one pole at 212 Hz, -6 dB per octave),
     as amateur FM transmitters pre-emphasise,
   - a DC blocker (about 8 Hz): a station off the tuned frequency gives
     the discriminator an offset.
   No AGC: the discriminator does not follow the signal's level.

       z --> low-pass BW/2 --> angle(y y'*) --> low-pass 3 kHz
           --> de-emphasis --> DC blocker --> x K_GAIN */

#include "rx.h"
#include "filt.h"

#define K_DEV    1.529f         /* 1 / 0.654: 5 kHz deviation to 1 */
#define K_DEEMPH 0.0274f        /* 1 - exp(-1 / (48 kHz * 750 us)) */
#define K_DC     0.999f
/* The de-emphasis takes 1 kHz down by about 14 dB; K_GAIN brings a
   1 kHz tone at 3 kHz deviation to about 0.1, agc.c's AGC_REF, the level
   of the other modes */
#define K_GAIN   0.8f

static struct lp lp_i, lp_q, lp_a;
static float pa, pb;            /* y[n-1] */
static float d, x1, h;          /* de-emphasis, DC blocker */
static float pwr;

static void nfm_reset(const struct rx_setup *s)
{
  float bw = s->hi - s->lo;

  lp_design(&lp_i, bw > 0.0f ? 0.5f * bw : 7500.0f);
  lp_copy(&lp_q, &lp_i);
  lp_design(&lp_a, 3000.0f);
  pa = pb = d = x1 = h = pwr = 0.0f;
}

static float nfm_frame(const struct rx_frame *f)
{
  float x, y, a, b, v;

  rx_iq(f, &x, &y);
  a = lp_run(&lp_i, x);
  b = lp_run(&lp_q, y);
  pwr = a * a + b * b;
  /* angle of (a + jb)(pa - j pb) */
  v = atan2_(b * pa - a * pb, a * pa + b * pb) * K_DEV;
  pa = a;
  pb = b;
  v = lp_run(&lp_a, v);
  d += K_DEEMPH * (v - d);
  h = d - x1 + K_DC * h;
  x1 = d;
  return h * K_GAIN;
}

static float nfm_power(void)
{
  return pwr;
}

const struct rx_machine rx_nfm = { "FM", nfm_reset, nfm_frame, nfm_power };
