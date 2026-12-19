/* The band scope: the FPGA's scope samples in, the stock program's sweep
   words out to the ARM, which draws them (src/drivers/scope_rx.c).

   What comes in [HW, 2026-12-10, captured on the radio with this
   program]: on SPORT3A, from the FPGA's DFR_SCIF line, a block of 1024
   complex samples (slot 0 I, slot 1 Q) every 1600 frames (33.3 ms):

       7FFFFF00 7FFFFF00      a marker frame
       I0 Q0 ... I1023 Q1023  1024 frames of samples (24 bits, left-
                              justified; the low byte is not data)
       80000000 80000000      575 idle frames, then the next marker

   The FPGA itself listens to the ARM's span words (it sits on the same
   RSPI3 lines) and decimates to 1536 kHz / f, f = the 31 word's bits
   8..0 = 1536 / span: so the samples are a little wider than the span.
   Its output gets smaller as f grows; the 31 word's bits 15..9,
   G = 18 + ceil(10 log2 f), say by how much: about G * 0.6 dB, so 1/10
   bit per unit [HW: the noise per bin fell 26.7 dB from 1000 to 50 kHz
   across, 14.8 dB of that from the narrower bins].

   What goes out [stock FW 0x12C130, 0x12C495; DSP.md "Band scope"], one
   word per frame in SPORT6B's slot 1, after each block:
   - 36 header words: bit 30, the tag of the last 30 word in bits 19..16,
     bits 15..8 counting down 36 .. 1;
   - 238 data words: bit 31, two 9-bit bins each, bin 2k in bits 16..8,
     bin 2k + 1 in bits 25..17; 475 bins, the lowest frequency first;
   - then 0 until the next sweep.
   The ARM drops a sweep whose tag is not the one it sent last.

   A bin is 2 per dB: bin = 2 (10 log10 P + 0.602 G) + SC_OFFSET, 0..511,
   as the stock program's 2 dB + offset (it adds 138..158 to its own dB
   scale, by band). P is the power in the FFT bins under the screen bin
   (the largest), a full-scale sine being 0 dB.

   The work after a block is spread over the frames that follow, a little
   in each (scope_frame), so the 48 kHz loop never stops for it: the bit
   reversal 64 samples a frame, the FFT 16 butterflies a frame, the
   screen bins 4 a frame; about 450 frames (9 ms) in all, well before
   the next block comes 1600 frames after the last. */

#include "scope.h"
#include "fmath.h"
#include "rx.h"

#define N      1024             /* samples per block, FFT points */
#define LOGN   10
#define BINS   475              /* screen bins in a sweep */
#define WORDS  238              /* data words: 2 bins each */
#define HEAD   36               /* header words */
#define MARK   0x7FFFFF00
#define IDLE   ((int)0x80000000)

/* Bin values of the noise: the stock screen shows about 0x60..0x90 there
   (DSP.md); SC_OFFSET puts this program's noise at 1000 kHz near 100. */
#define SC_OFFSET 277.0f

static float re[N], im[N];      /* the block, then its FFT */
static float wr[N / 2], wi[N / 2];      /* twiddles: exp(-2 pi i k / N) */
static int out[WORDS];          /* the sweep's data words */

static int got = -1;            /* samples of the block so far; -1: waiting */

/* The work on a block, a step at a time (work()) */
enum { IDLE_, BITREV, BUTTERFLY, BINS_ };
static int stage = IDLE_;
static int ci;                  /* BITREV: the index; BUTTERFLY: the group */
static int cj;                  /* BITREV: its bit reversal */
static int ck, clen, cstep;     /* BUTTERFLY: the butterfly, the length,
                                   the twiddle step N / clen */
static int cb;                  /* BINS_: the screen bin */
static float per, lo;           /* BINS_: FFT bins a screen bin, the FFT
                                   bin of the left edge (bin_scale()) */
static int bins[BINS + 1];
static int send = -1;           /* the next word to send: < 0 none, 0..HEAD-1
                                   header, then data */
static int tag;                 /* bits 23..20 of the last 30 word */
static int span_khz = 50;       /* across, from the 30 word */
static int fdec = 30;           /* the 31 word: decimation */
static int gain = 68;           /*   and the FPGA's gain step G */
volatile int scope_sweeps;      /* sweeps made (for the test) */

/* Our FPGA's scope (rx_ours; fpga/rtl/scope_set.sv, fpga/model/scope.py),
   any span: the ARM's words
     18 ss RRRR   the decimation R: the samples come at 64512 / R kHz, the
                  CIC's gain R^4 / 2^ss
     19 nnnnnn    the span across, in 100 Hz
   The 30 word still carries the tag. A screen bin is then
     2 (10 log10 P - 20 log10 (R^4 / 2^ss) + 6.02 log2 (1536 / span kHz)
        + SC_OURS) + SC_OFFSET
   The span term is stock's G (0.602 x 10 log2 f, f = 1536 / span): stock
   draws a carrier 20 dB higher each time the span is ten times narrower
   [HW, 2026-12-14, a HackRF carrier: 130 at 1000 kHz, 170 at 100], and
   so do we. SC_OURS puts ours on stock's there: our carrier came at 112
   at both spans with only the CIC's gain taken out and 45.1 dB. */
#define SC_OURS 50.4f
static int ours_r = 51;         /* R */
static int ours_span = 10000;   /* the span, 100 Hz */
static float ours_gain = 34.3f; /* the CIC's gain, dB (18) */
static float ours_db = 10.8f;   /* in place of 0.602 G (bin_scale) */

void scope_start(void)
{
  float c = 9.999811753e-01f, s = 6.135884649e-03f;    /* cos, sin 2 pi / N */
  float x = 1, y = 0, t;
  int k;

  /* twiddles by rotation; every 64 steps pulled back onto the circle */
  for (k = 0; k < N / 2; k++) {
    wr[k] = x;
    wi[k] = -y;
    t = x * c - y * s;
    y = x * s + y * c;
    x = t;
    if ((k & 63) == 63) {
      t = 1.5f - 0.5f * (x * x + y * y);        /* about 1 / |w| */
      x *= t;
      y *= t;
    }
  }
}

/* The Hann window at k, normalised (sum 1): 0.5 - 0.5 cos(2 pi k / N), the
   cosine from the twiddles. Worked out per sample, not kept: a table of N
   words did not fit with a digital mode's receiver (build_dsp.py). */
static float win(int k)
{
  float co = k < N / 2 ? wr[k] : -wr[k - N / 2];

  return (0.5f - 0.5f * co) * (2.0f / N);
}

void scope_command(int w)
{
  int top = (w >> 24) & 0xFF;

  if (top == 0x30) {
    tag = (w >> 20) & 0xF;
    span_khz = (w >> 8) & 0x3FF;
  } else if (top == 0x31) {
    fdec = w & 0x1FF;
    gain = (w >> 9) & 0x7F;
  } else if (top == 0x18) {
    int r = w & 0xFFFF, ss = (w >> 16) & 0x3F;

    ours_r = r > 0 ? r : 1;
    ours_gain = 6.0206f * (4.0f * log2f_((float)ours_r) - (float)ss);
  } else if (top == 0x19) {
    ours_span = w & 0xFFFFFF;
  }
}

/* per and lo for the span: the FFT's bins are fs / N wide, fs = 1536 kHz
   / f. Once a sweep: divisions are slow on the SHARC (no divider). */
static void bin_scale(void)
{
  float fs = rx_ours ? 64512.0f / (float)ours_r                 /* kHz */
                     : 1536.0f / (float)(fdec > 0 ? fdec : 1);
  float span = rx_ours ? (float)ours_span * 0.1f : (float)span_khz;   /* kHz */
  float k = (float)N / fs;                              /* FFT bins a kHz */

  per = span * k * (1.0f / BINS);
  lo = N / 2 - span * k * 0.5f;
  if (rx_ours)
    ours_db = SC_OURS - ours_gain + 6.0206f * log2f_(1536.0f / span);
}

/* One screen bin b: the largest power in the FFT bins under it, in dB,
   to 0..511. The FFT bins are taken negative frequencies first (k + N/2
   wraps them round): bin 0 is the left edge, span / 2 below the centre. */
static void screen_bin(int b)
{
  int k0 = (int)(lo + per * b), k1 = (int)(lo + per * (b + 1)), k;
  float p = 1e-20f, v;

  if (k1 <= k0)
    k1 = k0 + 1;
  for (k = k0; k < k1; k++)
    if (k >= 0 && k < N) {
      int kk = (k + N / 2) & (N - 1);
      float pk = re[kk] * re[kk] + im[kk] * im[kk];

      if (pk > p)
        p = pk;
    }
  v = 2.0f * (3.0103f * log2f_(p) + (rx_ours ? ours_db : 0.602f * (float)gain)) + SC_OFFSET;
  bins[b] = v < 0 ? 0 : v > 511 ? 511 : (int)v;
}

/* A slice of the work on the block in re/im: an in-place radix-2 FFT
   (decimation in time: the samples put in bit-reversed order first),
   then the screen bins, then the data words. */
static void work(void)
{
  int n;
  float tr, ti;

  switch (stage) {
  case BITREV:                  /* 64 indices a frame */
    for (n = 0; n < 64 && ci < N; n++, ci++) {
      int bit = N >> 1;

      if (ci < cj) {
        tr = re[ci]; re[ci] = re[cj]; re[cj] = tr;
        ti = im[ci]; im[ci] = im[cj]; im[cj] = ti;
      }
      for (; cj & bit; bit >>= 1)       /* cj: the next index, reversed */
        cj ^= bit;
      cj |= bit;
    }
    if (ci == N) {
      stage = BUTTERFLY;
      clen = 2;
      cstep = N / 2;
      ci = ck = 0;
    }
    break;
  case BUTTERFLY:               /* 16 butterflies a frame */
    for (n = 0; n < 16 && stage == BUTTERFLY; n++) {
      int half = clen >> 1, a = ci + ck, b = a + half;
      float c = wr[ck * cstep], s = wi[ck * cstep];

      tr = re[b] * c - im[b] * s;
      ti = re[b] * s + im[b] * c;
      re[b] = re[a] - tr;
      im[b] = im[a] - ti;
      re[a] += tr;
      im[a] += ti;
      if (++ck == half) {       /* the next group, or the next stage */
        ck = 0;
        ci += clen;
        if (ci == N) {
          ci = 0;
          clen <<= 1;
          cstep >>= 1;
          if (clen > N) {
            stage = BINS_;
            cb = 0;
            bin_scale();
          }
        }
      }
    }
    break;
  case BINS_:                   /* 4 screen bins a frame */
    for (n = 0; n < 4 && cb < BINS; n++, cb++)
      screen_bin(cb);
    if (cb == BINS) {
      bins[BINS] = 0;
      for (n = 0; n < WORDS; n++)
        out[n] = (int)0x80000000 | bins[2 * n + 1] << 17 | bins[2 * n] << 8;
      stage = IDLE_;
      send = 0;                 /* the words start */
      scope_sweeps++;
    }
    break;
  }
}

int scope_frame(int i, int q)
{
  static int prev_q;            /* the last frame's slot 1 */
  static int shifted;           /* the words one slot late (below) */
  int w = 0, si, sq;

  /* the low byte is not data: the stock program masks it off (FW
     0x1257B1), and a marker with it was not 7FFFFF00 [HW] */
  i &= (int)0xFFFFFF00;
  q &= (int)0xFFFFFF00;

  /* The pairs (I, Q) as the FPGA sends them. If SPORT3A's DMA started
     between a frame's two slots, every word sits one slot late in buf_sc:
     I in slot 1 of one frame, Q in slot 0 of the next. The marker shows
     which: both its words in one frame, or across two. */
  if (i == MARK && q == MARK)
    shifted = 0;
  else if (prev_q == MARK && i == MARK)
    shifted = 1;
  si = shifted ? prev_q : i;
  sq = shifted ? i : q;
  prev_q = q;

  /* in: wait for the marker, then take the block, unless the last one
     is still being worked on (it is not, at 1600 frames a block) */
  if (si == MARK && sq == MARK)
    got = stage == IDLE_ ? 0 : -1;
  else if (got >= 0 && got < N && si != IDLE) {
    float wk = win(got) * (1.0f / 2147483648.0f);

    re[got] = (float)si * wk;
    /* Stock FPGA's DFR_SCIF is mirrored like DFR_RXIF (agc.c); our FPGA
       (rx_ours) already negates Q in trx.sv. */
    im[got] = (rx_ours ? (float)sq : -(float)sq) * wk;
    if (++got == N) {
      got = -1;
      stage = BITREV;
      ci = cj = 0;
    }
  } else
    work();

  /* out: the header, then the data, then 0 */
  if (send >= 0 && send < HEAD)
    w = 0x40000000 | tag << 16 | (HEAD - send) << 8;
  else if (send >= HEAD && send < HEAD + WORDS)
    w = out[send - HEAD];
  if (send >= 0 && ++send == HEAD + WORDS)
    send = -1;
  return w;
}
