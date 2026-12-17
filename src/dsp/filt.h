/* Filters and oscillators for the receive machines (filt.c). */

#ifndef FILT_H
#define FILT_H

#define FS 48000.0f             /* the sample rate: one per audio frame */

/* A low-pass of order 8 (elliptic: 0.5 dB ripple, 80 dB down from 1.31
   times the cut-off), as four biquads, designed for any cut-off at run
   time. One per real signal: a complex one takes two with the same
   coefficients (lp_copy). */
#define LP_NBQ 4
struct lp {
  float c[LP_NBQ][5];           /* b0, b1, b2, a1, a2 (a0 = 1) */
  float s1[LP_NBQ], s2[LP_NBQ]; /* states, transposed direct form II */
};

/* The coefficients for cut-off hz (25 Hz .. 0.45 FS), states to zero. */
void lp_design(struct lp *f, float hz);

/* The same, in a shape, for the receive filter's SHAPE: LP_SHARP the
   elliptic above, LP_SOFT an inverse Chebyshev of order 8 (rounded
   shoulders, no ripple in the passband: 3 dB down at the cut-off, 70 dB
   from 1.66 times it). */
#define LP_SHARP 0
#define LP_SOFT  1
void lp_design_shape(struct lp *f, float hz, int shape);

/* f's coefficients into g, g's states to zero. */
void lp_copy(struct lp *g, const struct lp *f);

/* One sample through the filter. */
float lp_run(struct lp *f, float x);

/* A complex oscillator, e^(j 2 pi hz n / FS), by rotation. */
struct nco {
  float c, s;                   /* the value now */
  float dc, ds;                 /* the step */
};

void nco_set(struct nco *o, float hz);

/* The next value into o->c, o->s. */
void nco_step(struct nco *o);

/* sin and cos for |x| <= pi (to 2e-5), and atan2 (to 2e-6 rad). */
float sin_(float x);
float cos_(float x);
float atan2_(float y, float x);

/* sqrt for x >= 0, to float precision */
float sqrt_(float x);

#endif
