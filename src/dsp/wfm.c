/* The WFM receive machine (rx.h): broadcast FM, mono.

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
   fpga/model/ddc.py's design(48, 192000, 15000, 33000), summing to 1. */

#include "rds.h"
#include "rx.h"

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

static float x1;                /* x[n-1] */
static float h;                 /* the DC blocker's output */
static float y;                 /* the de-emphasis filter's output */
static float s1[NBQ], s2[NBQ];  /* the biquads' states */
static float pwr;               /* the IQ's power, for the S-meter */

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
static float hist[64];          /* the composite's last 64 samples, a ring */
static int hp;                  /* where the next goes */

static void wfm_reset(const struct rx_setup *setup)
{
  int k;

  (void)setup;                  /* nothing to set: the FPGA demodulates */
  pwr = 0.0f;

  x1 = h = y = 0;
  for (k = 0; k < NBQ; k++)
    s1[k] = s2[k] = 0;
  for (k = 0; k < 64; k++)
    hist[k] = 0;
  hp = 0;
  rds_reset();
}

/* Our FPGA's composite: this frame's four samples into the ring, then the
   FIR on the newest: 48 kHz, -1 .. 1. A 16-bit half's sign: (v ^ 0x8000)
   - 0x8000 (ints are 32 bits). */
static float composite(const struct rx_frame *f)
{
  int s[4], k;
  float a = 0.0f;

  s[0] = ((f->fm >> 16 & 0xFFFF) ^ 0x8000) - 0x8000;
  s[1] = ((f->fm & 0xFFFF) ^ 0x8000) - 0x8000;
  s[2] = ((f->fm1 >> 16 & 0xFFFF) ^ 0x8000) - 0x8000;
  s[3] = ((f->fm1 & 0xFFFF) ^ 0x8000) - 0x8000;
  for (k = 0; k < 4; k++) {
    hist[hp] = (float)s[k];
    hp = (hp + 1) & 63;
  }
  for (k = 0; k < NDEC; k++)
    a += wfm_dec[k] * hist[(hp - 1 - k) & 63];
  {                             /* RDS (rds.c): the same samples, -1..1 */
    float r[4];

    for (k = 0; k < 4; k++)
      r[k] = (float)s[k] * (1.0f / 32768.0f);
    rds_input(r);
  }
  return a * (1.0f / 32768.0f);
}

/* The low-pass: each biquad in transposed direct form II,
     out = b0 v + s1;  s1 = b1 v - a1 out + s2;  s2 = b2 v - a2 out */
static float lowpass(float v)
{
  int k;
  float o;

  for (k = 0; k < NBQ; k++) {
    o = lp[k][0] * v + s1[k];
    s1[k] = lp[k][1] * v - lp[k][3] * o + s2[k];
    s2[k] = lp[k][2] * v - lp[k][4] * o;
    v = o;
  }
  return v;
}

static float wfm_frame(const struct rx_frame *f)
{
  float x = rx_ours ? composite(f)
                    : (float)f->fm * (1.0f / 2147483648.0f);    /* to [-1, 1) */
  float i, q;

  rx_iq(f, &i, &q);             /* for the S-meter: the whole IQ band */
  pwr = i * i + q * q;

  h = (x - x1) + h * K_DC;
  x1 = x;
  y = y + (h - y) * K_DEEMPH;
  return lowpass(y) * K_GAIN;
}

/* The S-meter: the power of the whole IQ band (48 kHz wide), as
   status.c's offset was calibrated in WFM against stock. */
static float wfm_power(void)
{
  return pwr;
}

const struct rx_machine rx_wfm = { "WFM", wfm_reset, wfm_frame, wfm_power };
