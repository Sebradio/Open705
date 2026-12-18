/* The WFM receive machine (rx.h): broadcast FM, mono, and stereo with
   our FPGA (see "Stereo" below).

   The FPGA already demodulates wide FM: SPORT4B slot 0 carries the
   demodulated signal (the composite, with its 19 kHz pilot), 48 000
   samples a second. What is left to do here:

     x --> DC blocker --> de-emphasis (75 us) --> 15 kHz low-pass --> x K_GAIN

   - The DC blocker: h[n] = x[n] - x[n-1] + K_DC h[n-1], a high-pass at
     about 8 Hz. The demodulator's output has an offset when the station
     is off the tuned frequency.
   - The de-emphasis: one pole, y[n] = y[n-1] + K_DEEMPH (h[n] - y[n-1]),
     the 75 us of North American broadcasts (Europe and Asia use 50 us).
     It also takes the pilot down by about 13 dB.
   - The low-pass: flat to 15 kHz (the end of broadcast audio), at least
     60 dB down from 18 kHz, so the 19 kHz stereo pilot goes (70 dB down).
     Without it the pilot was a clear line in the USB audio [HW, 98.1 MHz].
     An elliptic filter, order 6, as three biquads:
         scipy.signal.ellip(6, 0.1, 60, 15000 / 24000, output='sos')
     0.1 dB ripple in the passband; its delay grows near 15 kHz, which the
     ear does not hear.
   - K_GAIN: the level. It was 2 at first: the samples then went past
     full scale and were clipped, and the distortion filled the band above
     15 kHz (-60 dB in the USB audio, where stock has -77 to -80 dB) [HW].
     With 0.5 that band is as stock's [HW, 98.1 MHz].

   tools/sharc/test_dsp_boot.py runs the same filters in Python and checks
   the output word for word.

   With our FPGA (rx_ours, fpga/rtl/rx_scope.sv) SPORT4B carries the whole
   composite at 192 kHz instead, for stereo and RDS later: four 16-bit
   samples a frame (slot 0 samples 0 and 1, slot 1 samples 2 and 3, the
   oldest in the top half of slot 0), full scale +-192 kHz as stock's
   24-bit audio. composite() brings it to 48 kHz first: a 47-tap FIR, flat
   to 15 kHz (+-0.16 dB), 97 dB down from 33 kHz (what folds below 15
   kHz), worked out once a frame on the newest sample. Its taps came from
   fpga/model/ddc.py's design(48, 192000, 15000, 33000), summing to 1.

   Stereo (ours, only with our FPGA's 192 kHz composite). The composite
   is  (L+R) + (L-R) sin(2wt) + p sin(wt),  w the 19 kHz pilot (ITU-R
   BS.450): the sum S as mono, the difference D on a 38 kHz subcarrier
   in step with the pilot.
   - A phase-locked loop on the pilot: an oscillator (c, s) = (cos ph,
     sin ph) at 192 kHz follows the pilot as cos(ph). The error  -x s  is
     (A/2) sin(pilot - ph) and much else (the audio, the subcarrier), so it
     is low-passed (K_E, about 300 Hz) and divided by the pilot's level
     (amp, the low-passed  x c, A/2 when locked). Then a proportional and
     an integral step (KP, KI: about 10 Hz wide, damping 0.7).
   - Cheaply: the SHARC has 5120 cycles a frame (245.76 MHz), and a sine
     and a division for each of the four samples took too many (the audio
     broke up [HW]). So the oscillator turns by a rotation, (c, s) times
     (cos d, sin d), d the step; the error and the level are summed over
     the frame's four samples and the loop moves once a frame (48 kHz,
     plenty for 10 Hz). d = W_PILOT + e, e about 1e-4: cos d and sin d by
     the first order from W_PILOT's. (c, s) is put back on the unit circle
     once a frame (the rotations' rounding).
   - Locked on a sin(wt) pilot, ph = wt - pi/2, so sin(2wt) = -sin(2ph):
     D = 2 x sin(2wt) low-passed, the product  x (-4 sin(ph) cos(ph)).
     It takes the same 47-tap FIR to 48 kHz as the sum, so both have the
     same delay. (A composite upside down turns L and R upside down both;
     it does not swap them.)
   - Then D gets the same de-emphasis and 15 kHz low-pass as S (its own
     filters' states); L = S + D, R = S - D (main.c).
   - Stereo is on when the pilot is there (amp over PILOT_MIN, about a
     third of a usual 8 % pilot) and the error stays small, for LOCK_N
     frames (0.25 s) on end; off as soon as that fails for as long. The
     ARM can ask for mono (the 66 word, wfm_mono). */

#include "filt.h"
#include "rds.h"
#include "rx.h"

#define PI 3.14159265f

#define K_DC     0.999f         /* DC blocker pole: about 8 Hz */
#define K_DEEMPH 0.2425f        /* 1 - exp(-1 / (48 kHz * 75 us)) */
#define K_GAIN   0.5f

/* The low-pass's biquads: b0, b1, b2, a1, a2 (a0 = 1), from the scipy
   call above, printed with 10 digits. */
#define NBQ 3
static const float lp[NBQ][5] = {
  { 1.032811772e-01f, 2.001029551e-01f, 1.032811772e-01f, -1.317152238e-01f, 1.056932748e-01f },
  { 1.000000000e+00f, 1.618106972e+00f, 1.000000000e+00f, 4.228367153e-01f, 5.335603761e-01f },
  { 1.000000000e+00f, 1.399786724e+00f, 1.000000000e+00f, 7.891744196e-01f, 8.664339257e-01f },
};

/* One channel's filters (the sum's, the difference's) */
struct chan {
  float x1;                     /* x[n-1] */
  float h;                      /* the DC blocker's output */
  float y;                      /* the de-emphasis filter's output */
  float s1[NBQ], s2[NBQ];       /* the biquads' states */
};
static struct chan sum, dif;
static float pwr;               /* the IQ's power, for the S-meter */

/* The stereo decoder (at 192 kHz) */
#define W_PILOT (2.0f * PI * 19000.0f / 192000.0f)
#define C_PILOT 0.8128467f      /* cos(W_PILOT) */
#define S_PILOT 0.5824777f      /* sin(W_PILOT) */
#define K_E     0.0385f         /* the error's low-pass, a frame: 1 - exp(-2 pi 300 / 48000) */
#define K_A     0.000654f       /* the level's: about 5 Hz */
#define KP      0.000463f       /* a sample's step: 2 * 0.7 * (2 pi 10) / 192000 */
#define KI      4.28e-7f        /* a frame's: 4 ((2 pi 10) / 192000)^2 */
#define PILOT_MIN 0.006f        /* amp: a pilot (A/2 is 0.017 at 8 % of 75 kHz) */
#define LOCK_N  12000           /* 0.25 s of frames */
static float pc = 1.0f, ps;    /* the oscillator: cos, sin of the pilot's phase */
static float fr, pv;            /* the loop's integral; its error now (about sin) */
static float ea, ia;            /* this frame's error and level, summed */
static float pe, amp;           /* the low-passed error; the pilot's level, A/2 */
static int lock_n, stereo;
static float d_out;             /* this frame's D, after its filters and K_GAIN */
int wfm_mono;                   /* the ARM's: mono only (the 66 word, main.c) */

#define NDEC 47
const float wfm_dec[NDEC] = {     /* rds.c uses it too */
  4.539895093e-06f, 2.259609567e-06f, -6.163304306e-05f, -3.059976695e-04f,
  -8.755291336e-04f, -1.809066836e-03f, -2.848873902e-03f, -3.327060807e-03f,
  -2.318111321e-03f, 8.411041957e-04f, 5.809462341e-03f, 1.071554095e-02f,
  1.240157041e-02f, 7.741131842e-03f, -4.274179098e-03f, -2.066190750e-02f,
  -3.406406026e-02f, -3.468574906e-02f, -1.427373377e-02f, 2.942325370e-02f,
  8.994325927e-02f, 1.529098706e-01f, 2.005575341e-01f, 2.183127509e-01f,
  2.005575341e-01f, 1.529098706e-01f, 8.994325927e-02f, 2.942325370e-02f,
  -1.427373377e-02f, -3.468574906e-02f, -3.406406026e-02f, -2.066190750e-02f,
  -4.274179098e-03f, 7.741131842e-03f, 1.240157041e-02f, 1.071554095e-02f,
  5.809462341e-03f, 8.411041957e-04f, -2.318111321e-03f, -3.327060807e-03f,
  -2.848873902e-03f, -1.809066836e-03f, -8.755291336e-04f, -3.059976695e-04f,
  -6.163304306e-05f, 2.259609567e-06f, 4.539895093e-06f
};
/* The last 64 samples of the composite, the stereo difference's product
   and RDS's I and Q, each a ring kept twice (n and n + 64), so that the
   FIR reads 47 in a row without wrapping */
static float hist[128], hist_d[128], hist_i[128], hist_q[128];
static int hp;                  /* where the next goes, 0..63 */

static void wfm_reset(const struct rx_setup *setup)
{
  int k;

  (void)setup;                  /* nothing to set: the FPGA demodulates */
  pwr = 0.0f;

  for (k = 0; k < NBQ; k++)
    sum.s1[k] = sum.s2[k] = dif.s1[k] = dif.s2[k] = 0;
  sum.x1 = sum.h = sum.y = dif.x1 = dif.h = dif.y = 0;
  for (k = 0; k < 128; k++)
    hist[k] = hist_d[k] = hist_i[k] = hist_q[k] = 0;
  hp = 0;
  pc = 1.0f;
  ps = fr = pv = ea = ia = pe = amp = d_out = 0;
  lock_n = stereo = 0;
  rds_reset();
}

/* The pilot's oscillator, a composite sample x (-1..1) at 192 kHz, one
   step d on: the difference's product, x times -2 sin(2 ph) */
static float pilot(float x, float cd, float sd)
{
  float c = pc, s = ps;

  ea -= x * s;
  ia += x * c;
  pc = c * cd - s * sd;
  ps = s * cd + c * sd;
  return x * (-4.0f * s * c);
}

/* The loop, once a frame after its four samples */
static void loop(void)
{
  float g = 1.5f - 0.5f * (pc * pc + ps * ps);      /* back to |1| */

  pc *= g;
  ps *= g;
  pe += K_E * (0.25f * ea - pe);
  amp += K_A * (0.25f * ia - amp);
  ea = ia = 0.0f;
  pv = pe / (amp > PILOT_MIN ? amp : PILOT_MIN);    /* about sin(pilot - ph) */
  if (pv > 1.0f)
    pv = 1.0f;
  else if (pv < -1.0f)
    pv = -1.0f;
  fr += KI * pv;
}

/* Stereo on or off, a frame at a time (see the top) */
static void lock(void)
{
  int ok = amp > PILOT_MIN && pe < 0.3f * amp && pe > -0.3f * amp;

  if (ok && lock_n < LOCK_N)
    lock_n++;
  else if (!ok && lock_n > 0)
    lock_n--;
  if (lock_n == LOCK_N)
    stereo = 1;
  else if (lock_n == 0)
    stereo = 0;
}

/* Our FPGA's composite: this frame's four samples into the rings, then
   the FIR on the newest: 48 kHz, -1 .. 1; the difference's into *d, and
   RDS's I and Q to rds_frame(), the same way. A 16-bit half's sign:
   (v ^ 0x8000) - 0x8000 (ints are 32 bits).
   The taps are symmetric (wfm_dec[k] = wfm_dec[46 - k]): 23 pairs and the
   middle one, one loop for the four (the SHARC has 5120 cycles a frame:
   four FIRs of 47 with a ring's wrap on every tap took too many). */
static float composite(const struct rx_frame *f, float *d)
{
  int s[4], k;
  float a, b, ri, rq;
  float e = fr + KP * pv;       /* this frame's step past W_PILOT */
  float cd = C_PILOT - e * S_PILOT, sd = S_PILOT + e * C_PILOT;
  const float *x0, *x1, *d0, *d1, *i0, *i1, *q0, *q1;

  s[0] = ((f->fm >> 16 & 0xFFFF) ^ 0x8000) - 0x8000;
  s[1] = ((f->fm & 0xFFFF) ^ 0x8000) - 0x8000;
  s[2] = ((f->fm1 >> 16 & 0xFFFF) ^ 0x8000) - 0x8000;
  s[3] = ((f->fm1 & 0xFFFF) ^ 0x8000) - 0x8000;
  for (k = 0; k < 4; k++) {
    float x = (float)s[k] * (1.0f / 32768.0f), v, vi, vq;

    v = pilot(x, cd, sd);
    rds_mix(x, &vi, &vq);
    hist[hp] = hist[hp + 64] = x;
    hist_d[hp] = hist_d[hp + 64] = v;
    hist_i[hp] = hist_i[hp + 64] = vi;
    hist_q[hp] = hist_q[hp + 64] = vq;
    hp = (hp + 1) & 63;
  }
  /* the newest is at hp - 1 + 64, the oldest of the 47 at hp + 17 */
  x1 = &hist[hp + 63];
  x0 = &hist[hp + 17];
  d1 = &hist_d[hp + 63];
  d0 = &hist_d[hp + 17];
  i1 = &hist_i[hp + 63];
  i0 = &hist_i[hp + 17];
  q1 = &hist_q[hp + 63];
  q0 = &hist_q[hp + 17];
  a = wfm_dec[23] * x1[-23];
  b = wfm_dec[23] * d1[-23];
  ri = wfm_dec[23] * i1[-23];
  rq = wfm_dec[23] * q1[-23];
  for (k = 0; k < 23; k++) {
    float h = wfm_dec[k];

    a += h * (x1[-k] + x0[k]);
    b += h * (d1[-k] + d0[k]);
    ri += h * (i1[-k] + i0[k]);
    rq += h * (q1[-k] + q0[k]);
  }
  *d = b;
  rds_frame(ri, rq);
  loop();
  lock();
  return a;
}

/* The low-pass: each biquad in transposed direct form II,
     out = b0 v + s1;  s1 = b1 v - a1 out + s2;  s2 = b2 v - a2 out */
static float lowpass(struct chan *c, float v)
{
  int k;
  float o;

  for (k = 0; k < NBQ; k++) {
    o = lp[k][0] * v + c->s1[k];
    c->s1[k] = lp[k][1] * v - lp[k][3] * o + c->s2[k];
    c->s2[k] = lp[k][2] * v - lp[k][4] * o;
    v = o;
  }
  return v;
}

/* A channel's filters: the DC blocker, the de-emphasis, the low-pass */
static float filters(struct chan *c, float x)
{
  c->h = (x - c->x1) + c->h * K_DC;
  c->x1 = x;
  c->y = c->y + (c->h - c->y) * K_DEEMPH;
  return lowpass(c, c->y) * K_GAIN;
}

static float wfm_frame(const struct rx_frame *f)
{
  float d = 0.0f;
  float x = rx_ours ? composite(f, &d)
                    : (float)f->fm * (1.0f / 2147483648.0f);    /* to [-1, 1) */
  float i, q;

  rx_iq(f, &i, &q);             /* for the S-meter: the whole IQ band */
  pwr = i * i + q * q;

  d_out = filters(&dif, d);     /* always, so its filters are ready */
  return filters(&sum, x);
}

/* The stereo difference D for this frame, as the sum's level: L = S + D,
   R = S - D; 0 when there is no stereo (or mono is asked) */
float wfm_side(void)
{
  return stereo && rx_ours && !wfm_mono ? d_out : 0.0f;
}

int wfm_stereo(void)
{
  return stereo && rx_ours && !wfm_mono;
}

/* The S-meter: the power of the whole IQ band (48 kHz wide), as
   status.c's offset was calibrated in WFM against stock. */
static float wfm_power(void)
{
  return pwr;
}

const struct rx_machine rx_wfm = { "WFM", wfm_reset, wfm_frame, wfm_power };
