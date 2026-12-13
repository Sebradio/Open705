/* The carrier's IQ for the ARM's reference calibration (ARM:
   app/refcal.c). While on (the 72 word), the baseband IQ (rx_iq: centred
   on the tuned frequency) is summed over 40 frames, 1200 sums a second,
   and each sum goes to the ARM in slot 0 as two words: tag FCAL_TAG_I with
   I, the next frame FCAL_TAG_Q with Q, a 16-bit sample in bits 23..8 as
   armlink.c's (scope_rx.c hands them to the ARM's calibration).

   The sum of 40 is a low-pass with nulls at every 1.2 kHz: a station's
   carrier within a few hundred Hz of the tuned frequency comes through,
   and so does what tells a station from a stray carrier (refcal.c): WWV's
   100 Hz time code, and CHU's 1 kHz ticks, 14 dB down and folded to 200 Hz
   from the carrier (a sum of 48, 1000 a second, nulled them exactly:
   a local oscillator's harmonic on 10 and 15 MHz passed for WWV, 2026-12-12).
   WWVH's 1.2 kHz ticks fall in a null. A slow gain keeps the samples
   between about a quarter and three quarters of full scale; a real gain
   that moves slowly does not move the phase, which is all the ARM
   measures. */

#include "fcal.h"

#define SUM_N 40                /* 48 kHz frames a sum: 1200 sums a second */
#define GAIN_MIN 1.0f
#define GAIN_MAX 1.0e9f

static int on;
static int n;
static float si, sq;
static float gain = 1.0e4f;
static int q_word;              /* Q's word, sent the frame after I's; 0 none */

static float absf(float v)
{
  return v < 0.0f ? -v : v;
}

static int word(int tag, float v)
{
  int s = v > 32767.0f ? 32767 : v < -32767.0f ? -32767 : (int)v;

  return tag << 24 | (s & 0xFFFF) << 8;
}

void fcal_command(int w)
{
  on = w & 1;
  n = 0;
  si = sq = 0.0f;
  q_word = 0;
}

int fcal_frame(const struct rx_frame *f)
{
  float x, y, m;
  int w = 0;

  if (!on)
    return 0;
  if (q_word) {
    w = q_word;
    q_word = 0;
  }
  rx_iq(f, &x, &y);
  si += x;
  sq += y;
  if (++n < SUM_N)
    return w;
  n = 0;
  x = si * gain;
  y = sq * gain;
  si = sq = 0.0f;
  m = absf(x) + absf(y);        /* about the magnitude (1 to 1.4 times) */
  if (m > 24000.0f && gain > GAIN_MIN)
    gain *= 0.9f;
  else if (m < 8000.0f && gain < GAIN_MAX)
    gain *= 1.03f;
  q_word = word(FCAL_TAG_Q, y);
  return w ? w : word(FCAL_TAG_I, x);
}
