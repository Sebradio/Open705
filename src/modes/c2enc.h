/* A Codec 2 3200 bit/s encoder in floating point, for the SHARC (it has
   an FPU; OpenDMR's c2enc.c is integer, for a CPU without one, and its
   64-bit sums are slow here). The analysis of OpenDMR's
   m17/codec2-3200.md section 9, as its float model
   m17/py/c2_3200_enc_model.py: our own code, the frames M17's voice
   streams carry (c2dec.c decodes them).

   A frame (20 ms, 160 samples at 8 kHz) in three calls, so that no call
   stalls the DSP's main loop for long: c2enc_sub() for each 10 ms half,
   then c2enc_frame() for the bits. */
#ifndef C2ENC_H
#define C2ENC_H

#include <stdint.h>

#define C2ENC_N 80              /* a subframe: 10 ms at 8 kHz */
#define C2ENC_M 320             /* the pitch analysis window, 40 ms */

struct c2enc {
  float sn[C2ENC_M];            /* the input, the newest last (int16 scale) */
  float nx1, ny1;               /* the pitch estimator's DC notch */
  float fir[48];                /* its low pass's input, a ring */
  int fir_pos;
  float dec[64];                /* its low pass's output, every 5th sample */
  int prev_bin;                 /* the last pitch estimate (its DFT bin) */
  int v[2];                     /* the two subframes' voicing */
  float wo;                     /* the second's fundamental, rad a sample */
};

void c2enc_init(struct c2enc *e);

/* The next 80 samples (int16 scale) into the analysis; @half 0 or 1, the
   subframe of the frame */
void c2enc_sub(struct c2enc *e, const float *pcm, int half);

/* After both halves: the frame's 8 bytes into @frame */
void c2enc_frame(struct c2enc *e, uint8_t *frame);

/* A silent frame (the decoder's comfort level), for a gap in the input */
void c2enc_silence(uint8_t *frame);

#endif
