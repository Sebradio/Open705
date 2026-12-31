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
   - AM: a 3 kHz low-pass, the limiter on the audio (never past 100 %
     modulation); z = peak (1 + a) / 2: the carrier at half the peak.
   - USB, LSB: COMP first, when on (below); then the Weaver method, as ssb.c's receiver in reverse: the
     audio shifted down by fa = 1500 Hz, low-passed to 1200 Hz (I and Q),
     then up by fa: the upper sideband, audio f at +f, 300..2700 Hz of
     the audio. LSB is its conjugate, audio f at -f. (Shifting down by
     fa instead, as before, put f at f - 3000 Hz: the lower sideband but
     upside down, 1 kHz at -2 kHz [HackRF, 2026-12-12].) Then the
     limiter, to the peak.
   - The ALC, SSB's and AM's: a limiter with a look-ahead. The ARM sends
     the peak, the level that just reaches the radio's ALC for its RF
     POWER on the band (the 6F word; radio.c alc_level): below it the RF
     follows the IF linearly, above it the radio's own ALC holds the
     power. The limiter keeps the envelope's peaks at it: their gain
     comes down over 0.5 ms before they leave (LA_N late), stays down
     while they last, and comes back over 200 ms. No sample is clipped,
     so no splatter, and loud or soft, speech reaches the RF POWER.
   - COMP, the speech compressor (SSB, as stock's; the 6A word): before
     the modulator, the audio's peak followed (2 ms up, 150 ms down) and
     the gain set to bring it to full scale, at most COMP level x 2 dB
     (0..20 dB) and never below 1: quiet speech comes up, loud stays.
     The average power rises, the peak stays the ALC's. The meter's
     reading is how far under its most the gain is (0..20 dB: louder
     speech, more compression), as stock's COMP meter.
   - CW, CW-R: a carrier at level FM_LEVEL keyed by the keyer's envelope
     (keyer.c) while the ARM has it on (CW), else for as long as the
     transmit bit is on.
   - RTTY, RTTY-R: a carrier (RTTY's mark), level FM_LEVEL.
   - The digital voice modes: the ARM's frequency (armlink.c link_tx()),
     Hz, a sample; its phase at level FM_LEVEL.
   Every mode ramps on and off over RAMP_N samples (raised cosine), so no
   key clicks.

   Test signals instead of the microphone, by hand from the ARM ("dsp w"):
     7E 00 0000   none: the microphone
     7E 01 LLLL   a tone (frequency by 7D), level L = LLLL / 32768
     7E 02 LLLL   two tones, 700 and 1900 Hz, L / 2 each
     7E 04 LLLL   the tone of 7E 01 at 8 L: up to 18 dB over full scale,
                  into the limiter (the ALC)
     7E 03 LLLL   in any mode, the transmit IF itself: e^(j 2 pi f t)
                  at level L, f the tone's (7D), to measure the
                  transmitter's passband with its power meter
     7D ffffff    the tone, Hz (signed 24 bits: below the carrier for
                  7E 03) */

#include "tx.h"
#include "rx.h"
#include "filt.h"
#include "fmath.h"
#include "armlink.h"
#include "keyer.h"

#define PI 3.14159265f
#define FM_LEVEL 0.25f
#define PEAK 0.03f              /* SSB's and AM's peak until the ARM sends one */
#define RAMP_N 240              /* 5 ms */
#define TDMA_RAMP_N 72          /* 1.5 ms ETSI DMR TDMA burst ramp */

/* The limiter (the ALC above) */
#define LA_N 96                 /* the look-ahead: 2 ms */
#define K_ATTACK 0.0408f        /* 1 - e^(-1 / (48 kHz x 0.5 ms)) */
#define K_RELEASE 0.000104f     /* 1 - e^(-1 / (48 kHz x 200 ms)) */
static float peak = PEAK;       /* the 6F word: the IF's peak */
static float la_i[LA_N], la_q[LA_N];
static int la_at;
static float lim_g, lim_want;   /* the gain, and the lowest wanted in the window */
static int lim_hold;            /* samples lim_want still holds */

/* COMP (above) */
#define K_COMP_UP 0.0104f       /* 1 - e^(-1 / (48 kHz x 2 ms)) */
#define K_COMP_DOWN 0.000139f   /* 1 - e^(-1 / (48 kHz x 150 ms)) */
#define K_METER 0.00139f        /* the meter's fall: 15 ms */
static int comp_on;
static float comp_max = 1.0f;   /* the most gain: 10^(level x 2 / 20) */
static float comp_max_db;
static float comp_peak;         /* the audio's peak, followed */
static float comp_meter = -1.0f;        /* dB; -1 none (not on, not SSB) */

/* The microphone's gain: its codec has 21 dB in front (board.c's set-up,
   as stock's); this is a guess, not yet set by ear [open]. */
#define MIC_GAIN 10.0f
static float mic1, mic_hp;      /* the high-pass's last input, output */

static int test;                /* 0, 1 tone, 2 two tones */
static float test_level;
static struct nco tone_a = { 1.0f, 0.0f, 0.99144486f, 0.13052619f }; /* 1 kHz */
static struct nco tone_b;
static struct nco ctcss_nco;    /* FM TX CTCSS sub-audible tone */
static int ctcss_on;
static float ctcss_hz;

static int was_on, mode_now;
static int ramp;                /* 0..RAMP_N: the envelope's step */
static float env;
static int tdma_ramp = TDMA_RAMP_N;
static float tdma_env = 1.0f;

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

/* 10^(2 level / 20): 0, 2 .. 20 dB */
static const float comp_gain[11] = {
  1.0f, 1.2589254f, 1.5848932f, 1.9952623f, 2.5118864f, 3.1622777f,
  3.9810717f, 5.0118723f, 6.3095734f, 7.9432823f, 10.0f,
};

void tx_comp(int w)
{
  int level = w & 0xFF;

  if (level > 10)
    level = 10;
  comp_on = (w >> 8) & 1;
  comp_max_db = 2.0f * (float)level;
  comp_max = comp_gain[level];
}

int tx_comp_meter(void)
{
  return was_on && comp_meter >= 0.0f ? (int)(comp_meter * 10.0f + 0.5f) : -1;
}

/* COMP on the audio @a: its gain, up to comp_max */
static float compress(float a)
{
  float m = a < 0.0f ? -a : a, g, db;

  comp_peak += (m > comp_peak ? K_COMP_UP : K_COMP_DOWN) * (m - comp_peak);
  g = comp_peak > 1e-6f ? 1.0f / comp_peak : comp_max;
  if (g > comp_max)
    g = comp_max;
  if (g < 1.0f)
    g = 1.0f;
  db = comp_max_db - 6.0206f * log2f_(g);         /* under the most */
  if (db < 0.0f)
    db = 0.0f;
  if (db > comp_meter)
    comp_meter = db;
  else
    comp_meter += K_METER * (db - comp_meter);
  return a * g;
}

void tx_peak(int w)
{
  int v = w & 0xFFFF;

  peak = v ? (float)v / 32768.0f : PEAK;
}

/* the limiter: @*zi, @*zq (peaks 1 wanted) LA_N samples late, their
   envelope no more than 1 */
static void limit(float *zi, float *zq)
{
  float m = sqrt_(*zi * *zi + *zq * *zq), want = m > 1.0f ? 1.0f / m : 1.0f;
  float di = la_i[la_at], dq = la_q[la_at];

  la_i[la_at] = *zi;
  la_q[la_at] = *zq;
  if (++la_at == LA_N)
    la_at = 0;
  if (want <= lim_want) {       /* a peak: held over the look-ahead */
    lim_want = want;
    lim_hold = LA_N;
  } else if (lim_hold > 0) {
    lim_hold--;
  } else {
    lim_want = want;
  }
  lim_g += (lim_want < lim_g ? K_ATTACK : K_RELEASE) * (lim_want - lim_g);
  di *= lim_g;
  dq *= lim_g;
  m = di * di + dq * dq;
  if (m > 1.0f) {               /* the attack's last 2 %: never past 1 */
    m = 1.0f / sqrt_(m);
    di *= m;
    dq *= m;
  }
  *zi = di;
  *zq = dq;
}

void tx_tone(int w)
{
  w &= 0xFFFFFF;
  if (w & 0x800000)
    w -= 0x1000000;
  nco_set(&tone_a, (float)w);
}

void tx_ctcss(int w)
{
  int d10 = w & 0xFFFF;

  if (d10 >= 500 && d10 <= 3000) {
    ctcss_hz = (float)d10 * 0.1f;
    nco_set(&ctcss_nco, ctcss_hz);
    ctcss_on = 1;
  } else {
    ctcss_on = 0;
  }
}

/* The set-up for @mode, at the start of a transmission */
static void tx_reset(int mode)
{
  int i;

  mode_now = mode;
  lp_design(&lp_a, 3000.0f);
  lp_design(&lp_i, 1200.0f);
  lp_copy(&lp_q, &lp_i);
  nco_set(&down, -1500.0f);
  nco_set(&up, 1500.0f);
  pre1 = 0.0f;
  phase = 0.0f;
  for (i = 0; i < LA_N; i++)
    la_i[i] = la_q[i] = 0.0f;
  la_at = 0;
  lim_g = lim_want = 1.0f;
  lim_hold = 0;
  comp_peak = 0.0f;
  comp_meter = comp_on && (mode == RX_USB || mode == RX_LSB) ? 0.0f : -1.0f;
  dev = (mode == RX_FMN ? 2500.0f : 5000.0f) / FS;
  if (force)
    mode = mode_now = force;
  dv = (mode >= RX_DSTAR && mode <= RX_NXDN96) || (link_usb_ft && mode == RX_USB);
  if (dv)
    link_tx_start();
  tdma_ramp = TDMA_RAMP_N;
  tdma_env = 1.0f;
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
  if (test == 1 || test == 4) {
    nco_step(&tone_a);
    return (test == 4 ? 8.0f : 1.0f) * test_level * tone_a.c;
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
  case RX_FMN: {
    float ctone = 0.0f;

    p = a - 0.9f * pre1;        /* pre-emphasis: a zero at 1.2 kHz */
    pre1 = a;
    p *= 3.0f;                  /* 0 dB at about 1 kHz */
    if (p > 1.0f)
      p = 1.0f;
    if (p < -1.0f)
      p = -1.0f;
    if (ctcss_on) {
      nco_step(&ctcss_nco);
      ctone = (mode_now == RX_FMN ? 300.0f / FS : 600.0f / FS) * ctcss_nco.c;
    }
    fm_phase(dev * lp_run(&lp_a, p) + ctone, &zi, &zq);
    break;
  }
  case RX_AM:
    zi = lp_run(&lp_a, a);
    zq = 0.0f;
    limit(&zi, &zq);            /* |a| <= 1: never past 100 % */
    zi = 0.5f * peak * (1.0f + zi);
    zq = 0.0f;
    break;
  case RX_USB:
  case RX_LSB:
    if (link_usb_ft && mode_now == RX_USB)
      a = link_tx(a) * (1.0f / LINK_DEV_FULL);
    else if (comp_on)
      a = compress(a);
    nco_step(&down);
    nco_step(&up);
    zi = lp_run(&lp_i, a * down.c); /* the audio shifted down by fa */
    zq = lp_run(&lp_q, a * down.s);
    p = zi * up.c - zq * up.s;  /* then up by fa: USB */
    zq = 2.0f * (zi * up.s + zq * up.c);
    zi = 2.0f * p;
    limit(&zi, &zq);
    zi *= peak;
    zq *= peak;
    if (mode_now == RX_LSB)
      zq = -zq;                 /* LSB: USB's conjugate */
    break;
  case RX_CW:
  case RX_CWR:
    zi = keyer_on() ? FM_LEVEL * keyer_env() : FM_LEVEL;
    break;
  case RX_RTTY:
  case RX_RTTYR:
    zi = FM_LEVEL;
    break;
  default:                      /* the digital modes */
    if (dv) {
      int rf = link_tx_rf_on();
      if (rf ? tdma_ramp < TDMA_RAMP_N : tdma_ramp > 0) {
        tdma_ramp += rf ? 1 : -1;
        tdma_env = 0.5f - 0.5f * cos_(PI * (float)tdma_ramp / (float)TDMA_RAMP_N);
      }
      fm_phase(dv_sign * link_tx(a) / FS, &zi, &zq);
      zi *= tdma_env;
      zq *= tdma_env;
    }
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
