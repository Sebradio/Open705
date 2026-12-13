/* Transmit: the samples to the FPGA on SPORT2A (the transmit IF).

   The transmit IF [HW, 2026-12-11, at 438.5 and 145.5 MHz, a DM-32
   receiving]:
   - complex baseband, 48 000 samples a second, slot 0 I, slot 1 Q, at
     the frequency the ARM tunes to: all zeros, no RF; a constant on I
     or on Q, a carrier there;
   - its spectrum inverted: I + jQ = e^(+j w t) came out 6 kHz BELOW the
     carrier for a tone of +6 kHz. So a signal z is sent as its
     conjugate: slot 0 Re z, slot 1 -Im z. Not checked on HF (no second
     receiver for it).
   - the level: the RF power follows |z| linearly up to about 0.03 of
     full scale (FORL and the DM-32's dBm, at RF POWER 10 %); above it
     the radio's ALC holds the power near the RF POWER setting (the drive
     DAC). A constant 0.25, as here for FM and CW, gave the same power as
     the stock program (1.15 W at 10 %, UHF).

   The modulators, by the receiver's mode (the 22 word, rx.h); the audio
   is the microphone's (SPORT3B's slot 1: board.h) or a test signal:
   - FM, FM-N: pre-emphasis (+6 dB an octave), a clipper, a 3 kHz
     low-pass, then the phase: 5 kHz deviation (FM-N 2.5 kHz) at full
     audio; constant level FM_LEVEL.
   - AM: a 3 kHz low-pass; z = PEAK (1 + m a) / 2: the carrier at half
     the peak, 100 % at |a| = 1.
   - USB, LSB: the Weaver method, as ssb.c's receiver in reverse: the
     audio shifted down by fa = 1500 Hz, low-passed to 1200 Hz (I and Q),
     then up by fa: the upper sideband, audio f at +f, 300..2700 Hz of
     the audio. LSB is its conjugate, audio f at -f. (Shifting down by
     fa instead, as before, put f at f - 3000 Hz: the lower sideband but
     upside down, 1 kHz at -2 kHz [HackRF, 2026-12-12].) Peak PEAK.
   - CW, CW-R, RTTY, RTTY-R: a carrier (key down for as long as the
     transmit bit is on; RTTY's mark), level FM_LEVEL.
   - The digital voice modes: the ARM's frequency (armlink.c link_tx()),
     Hz, a sample; its phase at level FM_LEVEL.
   Every mode ramps on and off over RAMP_N samples (raised cosine), so no
   key clicks.

   Test signals instead of the microphone, by hand from the ARM ("dsp w"):
     7E 00 0000   none: the microphone
     7E 01 LLLL   a tone (frequency by 7D), level L = LLLL / 32768
     7E 02 LLLL   two tones, 700 and 1900 Hz, L / 2 each
     7E 03 LLLL   in any mode, the transmit IF itself: e^(j 2 pi f t)
                  at level L, f the tone's (7D), to measure the
                  transmitter's passband with its power meter
     7D ffffff    the tone, Hz (signed 24 bits: below the carrier for
                  7E 03) */

#include "tx.h"
#include "rx.h"
#include "filt.h"
#include "armlink.h"

#define PI 3.14159265f
#define FM_LEVEL 0.25f
#define PEAK 0.03f
#define RAMP_N 240              /* 5 ms */

/* The microphone's gain: its codec has 21 dB in front (board.c's set-up,
   as stock's); this is a guess, not yet set by ear [open]. */
#define MIC_GAIN 10.0f
static float mic1, mic_hp;      /* the high-pass's last input, output */

static int test;                /* 0, 1 tone, 2 two tones */
static float test_level;
static struct nco tone_a = { 1.0f, 0.0f, 0.99144486f, 0.13052619f }; /* 1 kHz */
static struct nco tone_b;

static int was_on, mode_now;
static int ramp;                /* 0..RAMP_N: the envelope's step */
static float env;

static struct lp lp_a;          /* the audio's low-pass (FM, AM) */
static struct lp lp_i, lp_q;    /* SSB's */
static struct nco down, up;     /* SSB's shifts */
static float pre1;              /* FM's pre-emphasis: the last input */
static float phase;             /* FM's, in turns (cycles) */
static float dev;               /* FM's deviation, turns a sample at a = 1 */
static int force;               /* tx_force(): a digital mode's transmitter in any mode */
static float dv_sign = 1.0f;    /* tx_force() bit 8: the digital modes' frequency inverted */
static int dv;                  /* a digital voice mode transmits */

void tx_test(int w)
{
  test = (w >> 16) & 0xFF;
  test_level = (float)(short)(w & 0xFFFF) / 32768.0f;
  nco_set(&tone_b, 1900.0f);
  if (test == 2)
    nco_set(&tone_a, 700.0f);
}

void tx_force(int w)
{
  force = w & 0xFF;
  dv_sign = (w & 0x100) ? -1.0f : 1.0f;
}

void tx_tone(int w)
{
  w &= 0xFFFFFF;
  if (w & 0x800000)
    w -= 0x1000000;
  nco_set(&tone_a, (float)w);
}

/* The set-up for @mode, at the start of a transmission */
static void tx_reset(int mode)
{
  mode_now = mode;
  lp_design(&lp_a, 3000.0f);
  lp_design(&lp_i, 1200.0f);
  lp_copy(&lp_q, &lp_i);
  nco_set(&down, -1500.0f);
  nco_set(&up, 1500.0f);
  pre1 = 0.0f;
  phase = 0.0f;
  dev = (mode == RX_FMN ? 2500.0f : 5000.0f) / FS;
  if (force)
    mode = mode_now = force;
  dv = mode >= RX_DSTAR && mode <= RX_NXDN96;
  if (dv)
    link_tx_start();
}

/* FM: the carrier's phase advanced by @turns, the sample in *zi, *zq */
static void fm_phase(float turns, float *zi, float *zq)
{
  float p;

  phase += turns;
  phase -= (float)(int)phase;   /* to (-1, 1) turns */
  p = 2.0f * PI * phase;
  if (p > PI)
    p -= 2.0f * PI;
  if (p < -PI)
    p += 2.0f * PI;
  *zi = FM_LEVEL * cos_(p);
  *zq = FM_LEVEL * sin_(p);
}

/* the audio: the test signal, or @mic */
static float audio(float mic)
{
  if (test == 3)
    nco_step(&tone_a);          /* the IF's tone (tx_frame) */
  if (test == 1) {
    nco_step(&tone_a);
    return test_level * tone_a.c;
  }
  if (test == 2) {
    nco_step(&tone_a);
    nco_step(&tone_b);
    return 0.5f * test_level * (tone_a.c + tone_b.c);
  }
  /* the microphone: its codec's DC offset out (a high-pass at about
     40 Hz), then MIC_GAIN */
  mic_hp = mic - mic1 + 0.995f * mic_hp;
  mic1 = mic;
  return MIC_GAIN * mic_hp;
}

void tx_frame(int on, int mode, float mic, float *si, float *sq)
{
  float a, zi = 0.0f, zq = 0.0f, p;

  if (on && !was_on)
    tx_reset(mode);
  was_on = on;
  /* the envelope: a raised cosine over RAMP_N samples, up while on */
  if (on ? ramp < RAMP_N : ramp > 0) {
    ramp += on ? 1 : -1;
    env = 0.5f - 0.5f * cos_(PI * (float)ramp / (float)RAMP_N);
  }
  a = audio(mic);               /* always: the high-pass settled at the start */
  if (ramp == 0) {
    *si = *sq = 0.0f;
    return;
  }

  switch (mode_now) {
  case RX_FM:
  case RX_FMN:
    p = a - 0.9f * pre1;        /* pre-emphasis: a zero at 1.2 kHz */
    pre1 = a;
    p *= 3.0f;                  /* 0 dB at about 1 kHz */
    if (p > 1.0f)
      p = 1.0f;
    if (p < -1.0f)
      p = -1.0f;
    fm_phase(dev * lp_run(&lp_a, p), &zi, &zq);
    break;
  case RX_AM:
    zi = 0.5f * PEAK * (1.0f + lp_run(&lp_a, a));
    break;
  case RX_USB:
  case RX_LSB:
    nco_step(&down);
    nco_step(&up);
    zi = lp_run(&lp_i, a * down.c); /* the audio shifted down by fa */
    zq = lp_run(&lp_q, a * down.s);
    p = zi * up.c - zq * up.s;  /* then up by fa: USB */
    zq = 2.0f * PEAK * (zi * up.s + zq * up.c);
    zi = 2.0f * PEAK * p;
    if (mode_now == RX_LSB)
      zq = -zq;                 /* LSB: USB's conjugate */
    break;
  case RX_CW:
  case RX_CWR:
  case RX_RTTY:
  case RX_RTTYR:
    zi = FM_LEVEL;
    break;
  default:                      /* the digital modes */
    if (dv)
      fm_phase(dv_sign * link_tx(a) / FS, &zi, &zq);
    break;
  }
  if (test == 3) {              /* the IF's test tone, in place of the mode */
    zi = test_level * tone_a.c;
    zq = test_level * tone_a.s;
  }
  /* the transmit IF is inverted: send the conjugate */
  *si = env * zi;
  *sq = -env * zq;
}
