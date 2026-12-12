/* The AGC shared by the receive machines (rx.h), and rx_iq().

   The level L follows the signal's amplitude v: up within about 2 ms
   (K_ATTACK) when v is above it, down by e every time constant when v is
   below (the decay the 23 word's AGC setting picks: FAST, MID, SLOW).
   The gain is AGC_REF / L, at most G_MAX: with no signal the noise is
   brought up by at most G_MAX, and the RF gain knob lowers it.

   AGC_REF: the level the AGC holds the signal's envelope at. 0.3 was
   much louder than stock in USB (the USB audio clipped 83% of samples,
   stock's 27%, on 40 m FT8 [HW, 2026-12-10]); 0.1 still 43%; with
   0.06 37%, and the rms -2.6 dB against stock's -3.2: about as loud.
   G_MAX: 70 dB. The IQ's noise in 2.4 kHz is about -75 dB full scale on
   40 m [HW, 2026-12-10]: it comes out at about -5 dB, as a radio's hiss
   with the RF gain at the top. */

#include "rx.h"
#include "filt.h"

#define AGC_REF  0.06f
#define G_MAX    3162.0f        /* 70 dB */
#define K_ATTACK 0.0104f        /* 1 - exp(-1 / (2 ms * 48 kHz)) */

static float level;             /* L */
static float decay;             /* L's factor per sample, falling */
static int on;

/* exp(-x) for 0 <= x <= 1: a series to 1e-7 */
static float expm(float x)
{
  return 1.0f - x * (1.0f - x / 2.0f * (1.0f - x / 3.0f * (1.0f - x / 4.0f *
         (1.0f - x / 5.0f * (1.0f - x / 6.0f * (1.0f - x / 7.0f * (1.0f - x / 8.0f)))))));
}

void agc_reset(float seconds)
{
  on = seconds > 0.0f;
  decay = on ? expm(1.0f / (seconds * FS)) : 1.0f;
  level = AGC_REF / G_MAX;
}

float agc_gain(float v)
{
  if (!on)
    return 1.0f;
  if (v > level)
    level += (v - level) * K_ATTACK;
  else
    level *= decay;
  if (level < AGC_REF / G_MAX)
    level = AGC_REF / G_MAX;
  return AGC_REF / level;
}

void rx_iq(const struct rx_frame *f, float *x, float *y)
{
  /* the low byte is not data; I - jQ undoes the mirrored spectrum */
  *x = (float)(f->i & (int)0xFFFFFF00) * (1.0f / 2147483648.0f);
  *y = -(float)(f->q & (int)0xFFFFFF00) * (1.0f / 2147483648.0f);
}
