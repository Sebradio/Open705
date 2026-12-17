/* The SSB receive machine (rx.h): USB, LSB, CW, CW-R, RTTY, RTTY-R.

   All six hear one sideband of the IQ. A station d Hz above the tuned
   frequency is heard at
       audio = bfo + d   (USB, CW: the upper sideband)
       audio = bfo - d   (LSB, CW-R, RTTY: the lower one)
   with bfo the 11 word: 0 in SSB, the CW pitch, the RTTY mark (2125 Hz;
   Icom's RTTY is on the lower sideband, RTTY-R on the upper).

   The filter is the Weaver method: the passband [lo, hi] (audio Hz, from
   the 20 or 21 word), centred on fa = (lo + hi) / 2, is at baseband
   fb = side (fa - bfo). Shifted down by fb to 0 Hz, low-passed to half
   its width, then shifted up by fa, its real part is the audio:

       z --> x e^(-j 2 pi fb n / FS) --> low-pass (hi - lo) / 2 -->
           --> Re(y e^(+j 2 pi fa n / FS))       upper sideband
               Re(y e^(-j 2 pi fa n / FS))       lower sideband

   (the real part of a complex tone is half of it: times 2). The low-pass
   is filt.c's, at least 80 dB down from 1.35 times its cut-off, so
   about 1.2 kHz into the other sideband for a 2.4 kHz filter: the
   other sideband's audio is 80 dB down from there. */

#include "rx.h"
#include "filt.h"

static struct lp lp_i, lp_q;    /* the low-pass, on I and Q */
static struct nco down, up;     /* e^(-j 2 pi fb n), e^(+j 2 pi fa n) */
static int upper;               /* 1: the upper sideband */
static float pwr;               /* |y|^2 of the last sample */

static void ssb_reset(const struct rx_setup *s)
{
  float fa = 0.5f * (s->lo + s->hi);
  float fb;

  /* Needs sharc-toolchain with the reload.c find_equiv_reg fix: before
     it, g21k took r4 (just loaded with 0.5f) as already holding the 0 of
     this || chain, so upper was never 0 and LSB came out as USB
     [HW, 2026-12-10]. */
  upper = s->mode == RX_USB || s->mode == RX_CW || s->mode == RX_RTTYR;
  fb = upper ? fa - s->bfo : s->bfo - fa;
  lp_design_shape(&lp_i, 0.5f * (s->hi - s->lo), (int)s->shape);
  lp_copy(&lp_q, &lp_i);
  nco_set(&down, -fb);
  nco_set(&up, fa);
  agc_reset(s->agc_s);
  pwr = 0.0f;
}

static float ssb_frame(const struct rx_frame *f)
{
  float x, y, a, b, out;

  rx_iq(f, &x, &y);
  /* (x + jy)(c + js), the shift down */
  a = lp_run(&lp_i, x * down.c - y * down.s);
  b = lp_run(&lp_q, x * down.s + y * down.c);
  nco_step(&down);
  pwr = a * a + b * b;
  /* Re((a + jb)(c +- js)) */
  out = upper ? a * up.c - b * up.s : a * up.c + b * up.s;
  nco_step(&up);
  return 2.0f * out * agc_gain(sqrt_(pwr));
}

static float ssb_power(void)
{
  return pwr;
}

const struct rx_machine rx_ssb = { "SSB", ssb_reset, ssb_frame, ssb_power };
