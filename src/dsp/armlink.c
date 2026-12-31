/* The digital voice modes: the SHARC's part, the rates (armlink.h). */

#include "armlink.h"
#include "filt.h"

#define PI 3.14159265f
/* radians a sample to OpenDMR's units, 5 a Hz (dvfront.c's); TETRA uses
   2 a Hz (+-16.38 kHz full scale so 18 ksym/s pi/4-DQPSK never clips) */
#define K_DISC       (48000.0f / (2.0f * PI) * 5.0f)
#define K_DISC_TETRA (48000.0f / (2.0f * PI) * 2.0f)

/* The filters: windowed sincs (linear phase: an IIR's group delay would
   smear the 4FSK symbols, dvfront.c), cut at 0.45 of the low rate.
   - Decimating: D_TAPS a step of k, 48 taps for 8 kHz, as dvfront.c's.
   - Interpolating: I_TAPS a step: the images start at the low rate less
     the signal's top (M17 at 24 kHz: 20 kHz, its RRC to 3.6); 32 taps at
     k 2. Run a phase at a time: I_TAPS products a sample. */
#define K_MAX 6
#define D_TAPS 8
#define I_TAPS 16
#define CUT 0.45f

struct dec {
  int k, n;                     /* the factor (0: off), the taps */
  int pos, cnt;                 /* where the next input goes; inputs since the last output */
  float h[D_TAPS * K_MAX];
  float x[D_TAPS * K_MAX];
};

static int k_rx = 2, k_mic = 6, k_tx = 2;     /* M17's, till the ARM says */
static struct dec d_rx, d_rx_q, d_mic;
static int link_kind;           /* 0 FM disc, 1 AM env (ACARS), 2 24k I/Q (VDL2) */
static float am_e1, am_h;
static int iq_q_word;
static int k_audio;             /* the remote audio's factor, 0 off */
static struct dec d_audio, d_audio_r;
#define AQ 8                    /* the remote audio's queue, a power of 2 */
static int aq[AQ];
static int aq_in, aq_out;
static float h_tx[I_TAPS * K_MAX];
static float x_tx[I_TAPS];      /* the ARM's last samples, [0] the newest */
static int ph_tx;               /* 48 kHz frames since x_tx[0] came */
static float y_tx;              /* this frame's frequency, the sample's units */
static int tx_rf_on = 1;        /* 1: RF on; 0: DMR TDMA inactive slot (sentinel 0x8000) */

static struct lp lp_i, lp_q;    /* the receiver's channel */
static float pa, pb, pwr;
static float k_disc = K_DISC;

static void zero(float *x, int n)
{
  int i;

  for (i = 0; i < n; i++)
    x[i] = 0.0f;
}

static float wrap(float x)
{
  while (x > PI)
    x -= 2.0f * PI;
  while (x < -PI)
    x += 2.0f * PI;
  return x;
}

/* n taps of a low-pass at fc (a fraction of 48 kHz): sinc times a
   Blackman window, their sum @gain */
static void design(float *h, int n, float fc, float gain)
{
  float sum = 0.0f;
  int i;

  for (i = 0; i < n; i++) {
    float t = (float)i - 0.5f * (float)(n - 1);
    float w = 2.0f * PI * (float)i / (float)(n - 1);
    float s = t == 0.0f ? 2.0f * fc : sin_(wrap(2.0f * PI * fc * t)) / (PI * t);

    h[i] = s * (0.42f - 0.5f * cos_(wrap(w)) + 0.08f * cos_(wrap(2.0f * w)));
    sum += h[i];
  }
  for (i = 0; i < n; i++)
    h[i] *= gain / sum;
}

static void dec_set(struct dec *d, int k)
{
  d->k = k;
  d->n = D_TAPS * k;
  d->pos = d->cnt = 0;
  zero(d->x, D_TAPS * K_MAX);
  if (k > 1)
    design(d->h, d->n, CUT / (float)k, 1.0f);
}

/* one 48 kHz sample in; 1 with the low rate's in *out */
static int dec_put(struct dec *d, float v, float *out)
{
  int i, j;
  float y;

  if (d->k <= 1) {
    *out = v;
    return d->k;
  }
  d->x[d->pos] = v;
  if (++d->pos == d->n)
    d->pos = 0;
  if (++d->cnt < d->k)
    return 0;
  d->cnt = 0;
  y = 0.0f;                     /* d->x[d->pos] the oldest */
  for (i = 0, j = d->pos; i < d->n; i++) {
    y += d->x[j] * d->h[d->n - 1 - i];
    if (++j == d->n)
      j = 0;
  }
  *out = y;
  return 1;
}

static int sample_word(int tag, float v)
{
  int s = v > 32767.0f ? 32767 : v < -32767.0f ? -32767 : (int)v;

  return tag << 24 | (s & 0xFFFF) << 8;
}

static int factor(int x)
{
  return x < 0 || x > K_MAX ? 0 : x;
}

void link_audio_word(int w)
{
  int k = factor(w & 0xFF);

  if (k != k_audio) {
    k_audio = k;
    if (k) {
      dec_set(&d_audio, k);
      dec_set(&d_audio_r, k);
    }
    aq_in = aq_out = 0;
  }
}

static void queue(int w)
{
  if (aq_in - aq_out < AQ)      /* full: dropped (it should not be) */
    aq[aq_in++ & (AQ - 1)] = w;
}

void link_audio(float l, float r, int stereo)
{
  float v, u;
  int got;

  if (!k_audio)
    return;
  got = dec_put(&d_audio, l * 32768.0f, &v);
  dec_put(&d_audio_r, r * 32768.0f, &u);    /* in step, so it is ready */
  if (got) {
    queue(sample_word(LINK_TAG_AUDIO, v));
    if (stereo)
      queue(sample_word(LINK_TAG_AUDIO_R, u));
  }
}

int link_audio_take(void)
{
  return aq_in != aq_out ? aq[aq_out++ & (AQ - 1)] : 0;
}

int link_usb_ft;
static int rates_seen;

/* the 73 word, when it changed */
static void rates(void)
{
  int w = link_rate_word;

  int r = factor((w >> 16) & 0xFF), m = factor((w >> 8) & 0xFF), t = factor(w & 0xFF);

  if (w == rates_seen)
    return;
  rates_seen = w;

  if (r != k_rx) {
    dec_set(&d_rx, k_rx = r);
    dec_set(&d_rx_q, k_rx);
  }
  if (m != k_mic)
    dec_set(&d_mic, k_mic = m);
  if (t != k_tx) {
    k_tx = t;
    if (t > 1)                  /* gain k: one sample in k is not 0 */
      design(h_tx, I_TAPS * t, CUT / (float)t, (float)t);
    link_tx_start();
  }
}

void link_ssb_rx(float a)
{
  float v;

  rates();
  if (d_rx.n != D_TAPS * k_rx)
    dec_set(&d_rx, k_rx);
  if (dec_put(&d_rx, a * 32767.0f, &v))
    link_out = sample_word(LINK_TAG_RX, v);
}

/* the receive machine (rx.h): 12.5 kHz wide, NXDN48's 6.25, TETRA 25,
   VDL2 21, POCSAG 16 (±4.5 kHz wide), ACARS 8.5 (AM-MSK) */
static void link_rx_reset(const struct rx_setup *s)
{
  float channel_hz = s->mode == RX_NXDN48 ? 6250.0f
                   : s->mode == RX_TETRA  ? 25000.0f
                   : s->mode == RX_VDL2   ? 21000.0f
                   : s->mode == RX_POCSAG ? 16000.0f
                   : s->mode == RX_ACARS  ? 8500.0f
                   : 12500.0f;

  link_kind = s->mode == RX_ACARS ? 1 : s->mode == RX_VDL2 ? 2 : 0;
  k_disc = s->mode == RX_TETRA ? K_DISC_TETRA : K_DISC;
  rates();
  if (d_rx.n != D_TAPS * k_rx) {
    dec_set(&d_rx, k_rx);       /* the first time */
    dec_set(&d_rx_q, k_rx);
  }
  lp_design(&lp_i, 0.5f * channel_hz);
  lp_copy(&lp_q, &lp_i);
  if (link_kind == 1)
    agc_reset(0.5f);            /* gentle AM AGC for ACARS bursts (no noise pumping) */
  else if (link_kind == 2)
    agc_reset(0.25f);           /* smooth I/Q AGC for VDL2 D8PSK bursts */
  pa = pb = pwr = am_e1 = am_h = 0.0f;
  iq_q_word = 0;
}

static float link_rx(const struct rx_frame *f)
{
  float x, y, a, b, v, u;

  rates();
  rx_iq(f, &x, &y);
  a = lp_run(&lp_i, x);
  b = lp_run(&lp_q, y);
  pwr = a * a + b * b;
  if (link_kind == 1) {
    /* ACARS: AM envelope + DC blocker + properly scaled AGC (AGC_REF=0.06 -> ~11.8k peak) */
    float e = sqrt_(pwr);

    am_h = e - am_e1 + 0.992f * am_h;
    am_e1 = e;
    v = am_h * agc_gain(e) * 196608.0f;
    if (dec_put(&d_rx, v, &v))
      link_out = sample_word(LINK_TAG_RX, v);
  } else if (link_kind == 2) {
    /* VDL2: complex I/Q scaled identically by AGC (AGC_REF=0.06 -> ~7.9k RMS, +12 dB headroom) */
    float g = agc_gain(sqrt_(pwr)) * 131072.0f;
    int got;

    got = dec_put(&d_rx, a * g, &v);
    dec_put(&d_rx_q, b * g, &u);
    if (got) {
      link_out = sample_word(LINK_TAG_IQ_I, v);
      iq_q_word = sample_word(LINK_TAG_IQ_Q, u);
    } else if (iq_q_word) {
      link_out = iq_q_word;
      iq_q_word = 0;
    }
  } else {
    /* the frequency: the angle of (a + jb)(pa - j pb) */
    v = atan2_(b * pa - a * pb, a * pa + b * pb) * k_disc;
    pa = a;
    pb = b;
    if (dec_put(&d_rx, v, &v))
      link_out = sample_word(LINK_TAG_RX, v);
  }
  return 0.0f;                  /* the sound: the ARM's (main.c play_take()) */
}

static float link_rx_power(void)
{
  return pwr;
}

const struct rx_machine rx_link = { "link", link_rx_reset, link_rx, link_rx_power };

void link_tx_start(void)
{
  rates();
  if (d_mic.n != D_TAPS * k_mic)
    dec_set(&d_mic, k_mic);
  if (k_tx > 1 && h_tx[I_TAPS * k_tx / 2] == 0.0f)
    design(h_tx, I_TAPS * k_tx, CUT / (float)k_tx, (float)k_tx);
  zero(x_tx, I_TAPS);
  ph_tx = 0;
  y_tx = 0.0f;
  tx_rf_on = 1;
}

int link_tx_rf_on(void)
{
  return tx_rf_on;
}

static void play(int w);

float link_tx(float mic)
{
  float v;

  rates();
  play(link_play_word);
  if (dec_put(&d_mic, mic * 32768.0f, &v))
    link_out = sample_word(LINK_TAG_MIC, v);
  return y_tx * (LINK_DEV_FULL / 32768.0f);
}

/* The interpolator: the ARM's samples come one every k_tx frames; frame
   ph after one, the output is sum_j x[j] h[ph + j k] (the zeros between
   the samples left out). A sample missing: a 0 in its place; one early
   or late: taken where it comes. */
static void play(int w)
{
  int j, newest = ((w >> 8) & 0xFF) == LINK_PLAY_TX;
  const float *h;
  float y;

  if (k_tx == 0) {
    y_tx = 0.0f;
    return;
  }
  if (!newest && ++ph_tx < k_tx)
    goto run;
  for (j = I_TAPS - 1; j > 0; j--)
    x_tx[j] = x_tx[j - 1];
  if (newest) {
    int raw = (w >> 16) & 0xFFFF;
    if (raw == 0x8000) {
      tx_rf_on = 0;
      x_tx[0] = 0.0f;
    } else {
      tx_rf_on = 1;
      x_tx[0] = (float)(raw >= 0x8000 ? raw - 0x10000 : raw);
    }
  } else {
    x_tx[0] = 0.0f;
  }
  ph_tx = 0;
run:
  if (k_tx == 1) {
    y_tx = x_tx[0];
    return;
  }
  h = h_tx + ph_tx;
  y = 0.0f;
  for (j = 0; j < I_TAPS; j++)
    y += x_tx[j] * h[j * k_tx];
  y_tx = y;
}
