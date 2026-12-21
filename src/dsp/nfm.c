/* The FM receive machine (rx.h): narrow FM, 5 kHz deviation (FM-N 2.5).

   The passband (the 21 word's FIL1 15 kHz, FIL2 10, FIL3 7 wide about
   the carrier; or the 71 word's, any width, moved by the PBT) sets the
   filter: the IQ shifted down by its middle fc, low-passed to half its
   width (SHARP or SOFT, the 70 word), shifted back up, so a station
   keeps its frequency. The frequency is the phase step from
   one sample to the next, the angle of y[n] conj(y[n-1]): radians per
   sample, 2 pi 5000 / 48000 = 0.654 at 5 kHz deviation. Then
   - the audio low-pass at 3 kHz (speech: the rest is noise),
   - a de-emphasis of 750 us (one pole at 212 Hz, -6 dB per octave),
     as amateur FM transmitters pre-emphasise,
   - a DC blocker (about 8 Hz): a station off the tuned frequency gives
     the discriminator an offset.
   No AGC: the discriminator does not follow the signal's level.

       z --> x e^-j2pi fc n --> low-pass BW/2 --> x e^+j2pi fc n
           --> angle(y y'*) --> low-pass 3 kHz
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
static struct nco down, up;     /* e^(-j 2 pi fc n), e^(+j 2 pi fc n) */
static float pa, pb;            /* y[n-1] */
static float d, x1, h;          /* de-emphasis, DC blocker */
static float pwr;

/* RX CTCSS synchronous quadrature detector (decimated 16x -> 3000 Hz, 120 ms blocks)
 * + 300 Hz audio high-pass when active so the sub-audible tone is muted in the speaker */
static int ctcss_rx_on, ctcss_ok, ctcss_miss;
static int cdec, cblk;
static struct nco cnco;
static float clpf, ci, cq, ce;
static float hp3, hp3_x;

void nfm_ctcss(int w)
{
  int d10 = w & 0xFFFF;

  if (d10 >= 500 && d10 <= 3000) {
    /* nco_set divides by FS=48000; stepping every 16 frames (3000 Hz) -> multiply by 16 */
    nco_set(&cnco, (float)d10 * 1.6f);
    ctcss_rx_on = 1;
  } else {
    ctcss_rx_on = 0;
  }
  ctcss_ok = 0;
  ctcss_miss = 0;
  cdec = cblk = 0;
  clpf = ci = cq = ce = 0.0f;
}

int nfm_ctcss_ok(void)
{
  return ctcss_rx_on && ctcss_ok;
}

static void nfm_reset(const struct rx_setup *s)
{
  float bw = s->hi - s->lo;

  float fc = bw > 0.0f ? 0.5f * (s->lo + s->hi) : 0.0f;

  lp_design_shape(&lp_i, bw > 0.0f ? 0.5f * bw : 7500.0f, (int)s->shape);
  nco_set(&down, -fc);
  nco_set(&up, fc);
  lp_copy(&lp_q, &lp_i);
  lp_design(&lp_a, 3000.0f);
  pa = pb = d = x1 = h = pwr = 0.0f;
  hp3 = hp3_x = 0.0f;
  clpf = ci = cq = ce = 0.0f;
  cdec = cblk = 0;
  ctcss_ok = ctcss_miss = 0;
}

static float nfm_frame(const struct rx_frame *f)
{
  float x, y, a, b, c, v, out;

  rx_iq(f, &x, &y);
  c = lp_run(&lp_i, x * down.c - y * down.s);
  b = lp_run(&lp_q, x * down.s + y * down.c);
  nco_step(&down);
  /* back up by fc: (c + jb)(up.c + j up.s) */
  a = c * up.c - b * up.s;
  b = c * up.s + b * up.c;
  nco_step(&up);
  pwr = a * a + b * b;
  /* angle of (a + jb)(pa - j pb) */
  v = atan2_(b * pa - a * pb, a * pa + b * pb) * K_DEV;
  pa = a;
  pb = b;
  if (ctcss_rx_on) {
    /* 1-pole ~275 Hz low-pass isolates sub-audible band before 3 kHz correlation */
    clpf += 0.036f * (v - clpf);
    if (++cdec >= 16) {
      cdec = 0;
      ci += clpf * cnco.c;
      cq += clpf * cnco.s;
      ce += clpf * clpf;
      nco_step(&cnco);
      if (++cblk >= 360) {
        float mag2 = ci * ci + cq * cq;
        if (ce > 0.002f && mag2 > 45.0f * ce) {
          ctcss_ok = 1;
          ctcss_miss = 0;
        } else if (++ctcss_miss >= 2) {
          ctcss_ok = 0;
        }
        ci = cq = ce = 0.0f;
        cblk = 0;
      }
    }
  }
  v = lp_run(&lp_a, v);
  d += K_DEEMPH * (v - d);
  h = d - x1 + K_DC * h;
  x1 = d;
  out = h;
  if (ctcss_rx_on) {
    hp3 = 0.9615f * (hp3 + h - hp3_x);
    hp3_x = h;
    out = hp3;
  }
  return out * K_GAIN;
}

static float nfm_power(void)
{
  return pwr;
}

const struct rx_machine rx_nfm = { "FM", nfm_reset, nfm_frame, nfm_power };
