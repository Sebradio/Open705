/* The Codec 2 3200 encoder in floating point: see c2enc.h. Step by step
   as OpenDMR's float model (m17/py/c2_3200_enc_model.py), whose names
   the comments use:
   - the spectrum Sw: the input under a 278-sample Hann window (centred on
     the 40 ms window's middle, scaled to unit energy times 512), a 512
     point real FFT (a 256 point complex one, then the split);
   - the pitch: the squared input through a DC notch and a 600 Hz low
     pass, every 5th sample of the 40 ms (64) under a Hann window, its
     512 point spectrum; the strongest bin from 16 to 128, then the
     lowest of its sub-multiples that is a peak strong enough (weaker
     near the last estimate's);
   - the period refined to the one whose harmonics sum the most of |Sw|^2:
     +-5 samples in steps of 1, then +-1 in steps of 0.25;
   - the voicing: below 1 kHz, the harmonics' fit by the window's own
     spectrum (voiced at an SNR above 6 dB), then the low (< 2 kHz) and
     high energies' ratio;
   - once a frame, after the second subframe: the 10th order LPC of the
     whole windowed 40 ms (Levinson-Durbin), its energy, its LSPs (the
     roots of P and Q by a 0.01 grid and 6 bisections, after a 15 Hz
     bandwidth expansion); the frame's bits: v0, v1, Wo (7), E (5), the
     LSPs' differences (5 each), Gray coded, MSB first. */

#include <string.h>
#include "c2enc.h"
#include "dsp_math.h"         /* sin_(), cos_(), atan2_(), sqrt_(), log2f_() */

#define N C2ENC_N
#define M C2ENC_M
#define NW 278                  /* the analysis window's nonzero samples */
#define W0 21                   /* its first in sn (M / 2 - 139) */
#define HALF 139
#define PI 3.14159265f
#define WT_MAX 24               /* the window's spectrum kept to |bin| 24 */

/* the pitch estimator's 600 Hz low pass, 48 taps, symmetric: the first half */
static const float nlp_fir[24] = {
  -1.0818124e-03f, -1.1008344e-03f, -9.2768838e-04f, -4.2289438e-04f,
  5.5034190e-04f, 2.0029849e-03f, 3.7058509e-03f, 5.1449415e-03f,
  5.5924666e-03f, 4.3036754e-03f, 8.0284511e-04f, -4.8204610e-03f,
  -1.1705810e-02f, -1.8199275e-02f, -2.2065282e-02f, -2.0920610e-02f,
  -1.2808831e-02f, 3.2204775e-03f, 2.6683811e-02f, 5.5520624e-02f,
  8.6305944e-02f, 1.1480192e-01f, 1.3674206e-01f, 1.4867556e-01f,
};

/* tables, the same for every encoder (c2enc_init) */
static float tw[512];           /* cos(2 pi k / 512) */
static float win[NW];           /* the analysis window, unit energy x 512 */
static float nlp_w[64];         /* the pitch estimator's window */
static float wt[WT_MAX + 1];    /* the analysis window's spectrum at bin d */
static int tables;

/* work: the FFT's, the spectrum's */
static float zr[256], zi[256];
static float sr[257], si[257], pw[257];

/* sin, cos of any x (filt.h's want |x| <= pi) */
static float cos_any(float x)
{
  while (x > PI)
    x -= 2.0f * PI;
  while (x < -PI)
    x += 2.0f * PI;
  return cos_(x);
}

/* log10 */
static float log10_(float x)
{
  return 0.30103f * log2f_(x);
}

/* zr + j zi in place: the 256 point FFT, e^(-j) */
static void fft256(void)
{
  int i, j, k, h, bit;

  for (i = 1, j = 0; i < 256; i++) {    /* the bit-reversed order */
    for (bit = 128; j & bit; bit >>= 1)
      j ^= bit;
    j |= bit;
    if (i < j) {
      float t = zr[i];
      zr[i] = zr[j];
      zr[j] = t;
      t = zi[i];
      zi[i] = zi[j];
      zi[j] = t;
    }
  }
  for (h = 1; h < 256; h <<= 1) {
    int step = 256 / h;         /* e^(-j pi k / h): 512 a turn */
    for (k = 0; k < h; k++) {
      float c = tw[k * step], s = tw[(k * step - 128) & 511];
      for (i = k; i < 256; i += 2 * h) {
        int m = i + h;
        float tr = zr[m] * c + zi[m] * s;
        float ti = zi[m] * c - zr[m] * s;
        zr[m] = zr[i] - tr;
        zi[m] = zi[i] - ti;
        zr[i] += tr;
        zi[i] += ti;
      }
    }
  }
}

/* bin k (0..256) of the 512 point real transform whose even samples were
   in zr, odd in zi, after fft256() */
static void split(int k, float *xr, float *xi)
{
  int b = (256 - k) & 255;
  float ar = zr[k & 255], ai = zi[k & 255], br = zr[b], bi = -zi[b];
  float er = 0.5f * (ar + br), ei = 0.5f * (ai + bi);
  float or_ = 0.5f * (ai - bi), oi = -0.5f * (ar - br);
  float c = tw[k], s = tw[(k - 128) & 511];

  *xr = er + c * or_ + s * oi;
  *xi = ei + c * oi - s * or_;
}

static float pw_at(int b)
{
  return pw[b <= 256 ? b : 512 - b];
}

void c2enc_init(struct c2enc *e)
{
  int i, j, d;

  if (!tables) {
    float sum = 0.0f;

    for (i = 0; i < 512; i++)
      tw[i] = cos_any(2.0f * PI * (float)i / 512.0f);
    for (j = 0; j < NW; j++) {
      win[j] = 0.5f - 0.5f * cos_any(2.0f * PI * (float)j / (float)NW);
      sum += win[j] * win[j];
    }
    sum = 1.0f / sqrt_(sum * 512.0f);
    for (j = 0; j < NW; j++)
      win[j] *= sum;
    for (i = 0; i < 64; i++)
      nlp_w[i] = 0.5f - 0.5f * cos_any(2.0f * PI * (float)i / 63.0f);
    for (d = 0; d <= WT_MAX; d++) {
      float acc = 0.0f;
      for (j = 0; j < NW; j++)
        acc += win[j] * tw[((j - HALF) * d) & 511];
      wt[d] = acc;
    }
    tables = 1;
  }
  memset(e, 0, sizeof *e);
  for (i = 0; i < M; i++)
    e->sn[i] = 1.0f;
  e->prev_bin = 16;             /* 50 Hz */
}

/* the pitch estimator: the f0's bin (8000 / 2560 Hz a bin) */
static int nlp(struct c2enc *e)
{
  float f[130];
  float gmax = 0.0f;
  int i, j, k, gbin = 16, cbin, mult;

  memmove(e->dec, &e->dec[16], 48 * sizeof e->dec[0]);
  for (j = 0; j < N; j++) {
    float x = e->sn[M - N + j] * e->sn[M - N + j];
    float y = x - e->nx1 + 0.95f * e->ny1;

    e->nx1 = x;
    e->ny1 = y;
    e->fir[e->fir_pos] = y + 1.0f;
    e->fir_pos = e->fir_pos == 47 ? 0 : e->fir_pos + 1;
    if (j % 5 == 0) {           /* the low pass only where kept */
      int p = e->fir_pos, q = p == 0 ? 47 : p - 1;   /* the oldest, newest */
      float acc = 0.0f;

      for (k = 0; k < 24; k++) {
        acc += (e->fir[p] + e->fir[q]) * nlp_fir[k];
        p = p == 47 ? 0 : p + 1;
        q = q == 0 ? 47 : q - 1;
      }
      e->dec[48 + j / 5] = acc;
    }
  }
  for (i = 0; i < 256; i++)
    zr[i] = zi[i] = 0.0f;
  for (i = 0; i < 32; i++) {
    zr[i] = e->dec[2 * i] * nlp_w[2 * i];
    zi[i] = e->dec[2 * i + 1] * nlp_w[2 * i + 1];
  }
  fft256();
  for (k = 15; k <= 129; k++) {
    float xr, xi;

    split(k, &xr, &xi);
    f[k] = xr * xr + xi * xi;
  }
  for (k = 16; k <= 128; k++)
    if (f[k] > gmax) {
      gmax = f[k];
      gbin = k;
    }
  cbin = gbin;
  for (mult = 2; gbin / mult >= 16; mult++) {
    int b = gbin / mult, bmin = b * 4 / 5, bmax = b * 6 / 5, lbin;
    float thresh, lmax = 0.0f;

    if (bmin < 16)
      bmin = 16;
    thresh = 0.3f * gmax;
    if (e->prev_bin > bmin && e->prev_bin < bmax)
      thresh *= 0.5f;           /* near the last estimate: tracking */
    lbin = bmin;
    for (b = bmin; b <= bmax; b++)
      if (f[b] > lmax) {
        lmax = f[b];
        lbin = b;
      }
    if (lmax > thresh && lmax > f[lbin - 1] && lmax > f[lbin + 1])
      cbin = lbin;
  }
  e->prev_bin = cbin;
  return cbin;
}

/* Sw: the windowed input's spectrum into sr, si, |Sw|^2 into pw */
static void spectrum(const struct c2enc *e)
{
  int n, k;

  for (n = 0; n < 256; n++) {
    float v[2];
    int h;

    for (h = 0; h < 2; h++) {
      int t = 2 * n + h;        /* the window's second half at t = 0..138, */
      v[h] = 0.0f;              /* its first at 373..511 */
      if (t < HALF)
        v[h] = e->sn[M / 2 + t] * win[HALF + t];
      else if (t >= 512 - HALF)
        v[h] = e->sn[W0 + t - (512 - HALF)] * win[t - (512 - HALF)];
    }
    zr[n] = v[0];
    zi[n] = v[1];
  }
  fft256();
  for (k = 0; k <= 256; k++) {
    split(k, &sr[k], &si[k]);
    pw[k] = sr[k] * sr[k] + si[k] * si[k];
  }
}

/* the fundamental (rad a sample) between periods pmin and pmax, in steps
   of pstep, whose L harmonics (L of @wo) sum the most energy */
static float refine(float wo, float pmin, float pmax, float pstep)
{
  int L = (int)(PI / wo), m;
  float best_wo = wo, best_e = 0.0f, p;

  for (p = pmin; p <= pmax; p += pstep) {
    float w = 2.0f * PI / p, bf = 512.0f / p, cur = bf, en = 0.0f;

    for (m = 0; m < L; m++) {
      en += pw_at((int)(cur + 0.5f));
      cur += bf;
    }
    if (en > best_e) {
      best_e = en;
      best_wo = w;
    }
  }
  return best_wo;
}

/* 1 voiced */
static int voicing(float wo)
{
  int L = (int)(PI / wo), l1k, l2k, l, m, i, voiced;
  float bins = wo * (512.0f / (2.0f * PI));     /* a harmonic's spacing in bins */
  float sig = 1e-4f, err = 1e-4f, elow = 1e-4f, ehigh = 1e-4f;

  if (wo * (float)L >= 0.95f * PI)
    L--;
  l1k = L / 4;
  l2k = L / 2;
  for (m = 1; m <= L; m++) {    /* the harmonics' energies, A[m]^2 */
    int am = (int)(((float)m - 0.5f) * bins + 0.5f);
    int bm = (int)(((float)m + 0.5f) * bins + 0.5f);
    float a2 = 0.0f;

    for (i = am; i < bm; i++)
      a2 += pw_at(i);
    if (m <= l1k)
      sig += a2;
    if (m <= l2k)
      elow += a2;
    if (m >= l2k)
      ehigh += a2;
  }
  for (l = 1; l <= l1k; l++) {  /* the fit below 1 kHz */
    float lo = ((float)l - 0.5f) * bins, hi = ((float)l + 0.5f) * bins;
    int al = (int)lo, bl = (int)hi, off;
    float nr = 0.0f, ni = 0.0f, den = 0.0f, ar, ai;

    if ((float)al < lo)         /* ceil */
      al++;
    if ((float)bl < hi)
      bl++;
    off = (int)(256.0f - (float)l * bins + 0.5f);
    for (m = al; m < bl; m++) {
      int d = off + m - 256;
      float w;

      if (d < 0)
        d = -d;
      w = d <= WT_MAX ? wt[d] : 0.0f;
      nr += sr[m] * w;
      ni += si[m] * w;
      den += w * w;
    }
    ar = den > 0.0f ? nr / den : 0.0f;
    ai = den > 0.0f ? ni / den : 0.0f;
    for (m = al; m < bl; m++) {
      int d = off + m - 256;
      float w, er, ei;

      if (d < 0)
        d = -d;
      w = d <= WT_MAX ? wt[d] : 0.0f;
      er = sr[m] - ar * w;
      ei = si[m] - ai * w;
      err += er * er + ei * ei;
    }
  }
  voiced = sig > 3.9810717f * err;      /* SNR > 6 dB */
  if (!voiced && elow > 10.0f * ehigh)  /* the lows 10 dB above the highs */
    voiced = 1;
  if (voiced) {
    if (ehigh > 10.0f * elow)
      voiced = 0;
    if (elow * 2.5118864f < ehigh && wo <= 60.0f * 2.0f * PI / 8000.0f)
      voiced = 0;               /* 4 dB below, f0 <= 60 Hz */
  }
  return voiced;
}

void c2enc_sub(struct c2enc *e, const float *pcm, int half)
{
  float pitch, wo;

  memmove(e->sn, &e->sn[N], (M - N) * sizeof e->sn[0]);
  memcpy(&e->sn[M - N], pcm, N * sizeof e->sn[0]);
  pitch = 2560.0f / (float)nlp(e);
  spectrum(e);
  wo = refine(2.0f * PI / pitch, pitch - 5.0f, pitch + 5.0f, 1.0f);
  pitch = 2.0f * PI / wo;
  wo = refine(wo, pitch - 1.0f, pitch + 1.0f, 0.25f);
  if (wo < 2.0f * PI / 160.0f)
    wo = 2.0f * PI / 160.0f;
  if (wo > 2.0f * PI / 20.0f)
    wo = 2.0f * PI / 20.0f;
  e->v[half & 1] = voicing(wo);
  e->wo = wo;
}

/* sum c[5 - i] T_i(x), i = 0..5 */
static float cheb(const float *c, float x)
{
  float t0 = 1.0f, t1 = x, t2, sum = c[5] + c[4] * x;
  int i;

  for (i = 2; i <= 5; i++) {
    t2 = 2.0f * x * t1 - t0;
    sum += c[5 - i] * t2;
    t0 = t1;
    t1 = t2;
  }
  return sum;
}

/* the energy and the LSPs (Hz) of the windowed 40 ms: 0 if silent */
static float lpc(const struct c2enc *e, float *hz)
{
  static const float bw_exp[11] = {   /* 0.994^i: 15 Hz wider */
    1.0f, 0.994f, 0.988036f, 0.982107784f, 0.976215137f, 0.970357846f,
    0.964535699f, 0.958748485f, 0.952995994f, 0.947278018f, 0.94159435f,
  };
  static float x[NW];
  float r[11], a[11], t[11], p[6], q[6], root[10];
  float err, en, xl, xr, xm;
  int i, j, k, roots = 0;

  for (i = 0; i < 10; i++)
    hz[i] = 400.0f * (float)i;  /* pi i / 10: the fallback */
  for (j = 0; j < NW; j++)
    x[j] = e->sn[W0 + j] * win[j];
  for (k = 0; k <= 10; k++) {
    float acc = 0.0f;
    for (j = 0; j + k < NW; j++)
      acc += x[j] * x[j + k];
    r[k] = acc;
  }
  if (r[0] <= 0.0f)
    return 0.0f;
  for (k = 0; k <= 10; k++)
    a[k] = 0.0f;
  a[0] = 1.0f;
  err = r[0];
  for (i = 1; i <= 10; i++) {   /* Levinson-Durbin */
    float s = 0.0f, kk;

    for (j = 1; j < i; j++)
      s += a[j] * r[i - j];
    kk = -(r[i] + s) / err;
    if (kk > 1.0f || kk < -1.0f)
      kk = 0.0f;
    for (j = 1; j < i; j++)
      t[j] = a[j] + kk * a[i - j];
    for (j = 1; j < i; j++)
      a[j] = t[j];
    a[i] = kk;
    err *= 1.0f - kk * kk;
  }
  en = 0.0f;
  for (k = 0; k <= 10; k++)
    en += a[k] * r[k];
  for (k = 0; k <= 10; k++)
    a[k] *= bw_exp[k];
  p[0] = q[0] = 1.0f;
  for (i = 1; i <= 5; i++) {
    p[i] = a[i] + a[11 - i] - p[i - 1];
    q[i] = a[i] - a[11 - i] + q[i - 1];
  }
  for (i = 0; i < 5; i++) {
    p[i] *= 2.0f;
    q[i] *= 2.0f;
  }
  xl = 1.0f;
  xr = 0.0f;
  xm = 0.0f;
  for (j = 0; j < 10; j++) {    /* the roots, P's and Q's alternately */
    const float *c = (j & 1) ? q : p;
    float psuml = cheb(c, xl), psumr, psumm;
    int found = 0, b;

    while (!found && xr >= -1.0f) {
      xr = xl - 0.01f;
      psumr = cheb(c, xr);
      if (psumr * psuml < 0.0f || psumr == 0.0f) {
        roots++;
        for (b = 0; b <= 5; b++) {
          xm = 0.5f * (xl + xr);
          psumm = cheb(c, xm);
          if (psumm * psuml > 0.0f) {
            psuml = psumm;
            xl = xm;
          } else
            xr = xm;
        }
        root[j] = xm;
        xl = xm;
        found = 1;
      } else {
        psuml = psumr;
        xl = xr;
      }
    }
  }
  if (roots == 10)
    for (i = 0; i < 10; i++) {
      float c = root[i];

      if (c > 1.0f)
        c = 1.0f;
      if (c < -1.0f)
        c = -1.0f;
      /* acos: 4000 / pi Hz a radian */
      hz[i] = (4000.0f / PI) * atan2_(sqrt_((1.0f - c) * (1.0f + c)), c);
    }
  return en;
}

/* the LSP difference i's step k, Hz */
static float lspd(int i, int k)
{
  if (i >= 3 && i <= 5 && k >= 8)
    return 250.0f + 50.0f * (float)(k - 8);
  return 25.0f * (float)(k + 1);
}

static void put(uint8_t *frame, int *bit, int v, int width)
{
  int i;

  v ^= v >> 1;                  /* Gray */
  for (i = width - 1; i >= 0; i--, (*bit)++)
    if ((v >> i) & 1)
      frame[*bit >> 3] |= 0x80 >> (*bit & 7);
}

static void pack(uint8_t *frame, int v0, int v1, int wi, int ei, const float *hz)
{
  float q = 0.0f;
  int bit = 0, i, k;

  for (i = 0; i < 8; i++)
    frame[i] = 0;
  put(frame, &bit, v0, 1);
  put(frame, &bit, v1, 1);
  put(frame, &bit, wi, 7);
  put(frame, &bit, ei, 5);
  for (i = 0; i < 10; i++) {    /* each LSP as its difference from the */
    float d = hz[i] - q, best_err = 1e9f;  /* last quantised one */
    int best = 0;

    for (k = 0; k < 32; k++) {
      float er = d - lspd(i, k);
      if (er < 0.0f)
        er = -er;
      if (er < best_err) {
        best_err = er;
        best = k;
      }
    }
    q += lspd(i, best);
    put(frame, &bit, best, 5);
  }
}

void c2enc_frame(struct c2enc *e, uint8_t *frame)
{
  const float wo_min = 2.0f * PI / 160.0f, wo_max = 2.0f * PI / 20.0f;
  float hz[10], en;
  int wi, ei = 0;

  wi = (int)(128.0f * (e->wo - wo_min) / (wo_max - wo_min) + 0.5f);
  if (wi < 0)
    wi = 0;
  if (wi > 127)
    wi = 127;
  en = lpc(e, hz);
  if (en > 0.0f) {              /* 32 (10 log10 E + 10) / 50, rounded */
    float v = 32.0f * (10.0f * log10_(en) + 10.0f) / 50.0f + 0.5f;
    ei = v < 0.0f ? 0 : v > 31.0f ? 31 : (int)v;
  }
  pack(frame, e->v[0], e->v[1], wi, ei, hz);
}

void c2enc_silence(uint8_t *frame)
{
  float hz[10];
  int i;

  for (i = 0; i < 10; i++)
    hz[i] = 400.0f * (float)i;
  pack(frame, 0, 0, 0, 0, hz);
}
