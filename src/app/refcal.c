/* The reference oscillator's calibration against a time station (refcal.h).
 *
 * The carrier's IQ: src/dsp/fcal.c sums the receiver's baseband (centred
 * on the tuned frequency, a station above it at a positive frequency) over
 * 40 frames and sends the sums, 1200 a second, as two slot-0 words each;
 * scope_rx.c hands them to on_sample() in the radio task, which keeps
 * them in a ring. This task does the rest, with the VFP (built with the
 * modes' FPU flags, src/Makefile).
 *
 * The measurement, at a station tuned in AM:
 *   - coarse: four 1024-point spectra (Hann) of 1024 samples each, their
 *     powers summed; the strongest bin within +-COARSE_HZ, its neighbours'
 *     parabola for the fraction of a bin: about 0.1 Hz. The peak against
 *     the mean of the bins round it is the carrier's SNR, which says if
 *     the station is good enough. The same spectra show the station's
 *     mark (refcal.h): the strongest bin within MARK_BINS of 100 and
 *     200 Hz either side of the carrier, against the median bin;
 *   - fine: FINE_N samples mixed down by the coarse frequency and summed
 *     in blocks of 120 (10 a second: the station's tones and ticks, 100 Hz
 *     and more from the carrier, are gone), then the mean phase step
 *     between blocks: the rest of the offset, to a few mHz over 10 s
 *     (the ionosphere's Doppler moves HF carriers by about that much).
 *
 * The trim: REFV (radio.c) steers the 64.512 MHz TCXO, the reference of
 * the receiver's every oscillator: about 15 ppm over 0..0x1FF, but near
 * 0xFF about 0.017 ppm a step [HW, WWV 15 MHz, 2026-12-12: 0xFF to 0xE6
 * moved the carrier 6.37 Hz], the frequency going up with the trim. With
 * the reference e high, the radio tunes e x f high and a carrier comes
 * e x f low: the error is -offset / f. The first step uses that slope;
 * the next ones the slope measured between the last two trims, if it is
 * believable. */
#include <stdint.h>

#define LOG_TAG "refcal"

#include "FreeRTOS.h"
#include "task.h"
#include "lib.h"
#include "log.h"
#include "radio.h"
#include "scope_rx.h"
#include "settings.h"
#include "dsp_math.h"
#include "refcal.h"

const struct refcal_station refcal_stations[REFCAL_STATIONS] = {
    /* CHU: upper sideband with its carrier, so its 1 kHz ticks come on one
     * side (which, depends on how the IQ is turned: either is taken) */
    { 3330000, "CHU 3.330", 200, 0 }, { 7850000, "CHU 7.850", 200, 0 },
    { 14670000, "CHU 14.670", 200, 0 },
    /* WWV and WWVH: AM, the 100 Hz time code on both sides */
    { 2500000, "WWV 2.5", 100, 1 }, { 5000000, "WWV 5", 100, 1 },
    { 10000000, "WWV 10", 100, 1 }, { 15000000, "WWV 15", 100, 1 },
    { 20000000, "WWV 20", 100, 1 }, { 25000000, "WWV 25", 100, 1 },
};

struct refcal_state refcal = { .scan_at = -1, .station = -1 };

#define PI 3.14159265f
#define RATE 1200.0f                    /* IQ samples a second (fcal.c) */
#define RING 16384                      /* 13.6 s of them */
#define NFFT 1024                       /* bins of 1.17 Hz */
#define COARSE_BLOCKS 4
#define COARSE_HZ 400                   /* the carrier searched for within this */
#define MARK_BINS 3                     /* a mark looked for this far round its place */
#define FINE_N 12000                    /* 10 s */
#define FINE_BLOCK 120                  /* 0.1 s */
#define MIN_SNR_DB 15                   /* a carrier this far above the noise, or not used */
#define PPM_A_STEP 0.017f               /* the trim's step near 0xFF, measured */
#define ROUNDS 5
#define SCAN_SETTLE_MS 1200             /* after tuning: the AGC, the S-meter */
#define SCAN_READ_MS 800
#define TUNE_SETTLE_MS 1000
#define TRIM_SETTLE_MS 1500             /* after a new trim: REFV's low-pass, the PLLs */
#define IQ_SETTLE_MS 500                /* fcal.c's gain */

/* ------------------------------------------------------------ the samples */

static int16_t ring_i[RING], ring_q[RING];
static volatile uint32_t n_in;          /* samples received */
static int16_t pending_i;
static int have_i;

/* the radio task (scope_poll): an I word, then its Q */
static void on_sample(int tag, int16_t s)
{
    if (tag == SCOPE_TAG_FCAL_I) {
        pending_i = s;
        have_i = 1;
    } else if (have_i) {
        uint32_t n = n_in;

        ring_i[n % RING] = pending_i;
        ring_q[n % RING] = s;
        n_in = n + 1;
        have_i = 0;
    }
}

/* ------------------------------------------------------------ waiting */

static TaskHandle_t task;
static volatile int stop_asked;

static void changed(void)
{
    refcal.seq++;
}

/* refcal.msg: @fmt with @name for its %s, or @fmt as it is */
static void message(const char *fmt, const char *name)
{
    if (name)
        format(refcal.msg, sizeof refcal.msg, fmt, name);
    else
        format(refcal.msg, sizeof refcal.msg, "%s", fmt);
    changed();
}

/* @ms, or less if asked to stop: 0 done, -1 stopped */
static int wait_ms(int ms)
{
    while (ms > 0) {
        int d = ms > 100 ? 100 : ms;

        if (stop_asked)
            return -1;
        vTaskDelay(pdMS_TO_TICKS(d));
        ms -= d;
    }
    return stop_asked ? -1 : 0;
}

/* the index of the first of @n new samples, once they are in; -1 stopped
 * or none came (fcal.c silent) */
static int collect(int n, uint32_t *first)
{
    uint32_t start = n_in, last = start;
    TickType_t heard = xTaskGetTickCount();

    *first = start;
    while (n_in - start < (uint32_t)n) {
        if (wait_ms(50))
            return -1;
        if (n_in != last) {
            last = n_in;
            heard = xTaskGetTickCount();
        } else if (xTaskGetTickCount() - heard > pdMS_TO_TICKS(1000)) {
            message("No IQ from the DSP", 0);
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------ the maths */

static float wrap(float a)              /* to -pi..pi */
{
    while (a > PI)
        a -= 2.0f * PI;
    while (a < -PI)
        a += 2.0f * PI;
    return a;
}

static float fre[NFFT], fim[NFFT], power[NFFT];

/* in place, radix 2 */
static void fft(float *re, float *im, int n)
{
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;

        for (; j & bit; bit >>= 1)
            j ^= bit;
        j |= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float a = -2.0f * PI / (float)len;

        for (int k = 0; k < len / 2; k++) {
            float wr = cos_(a * (float)k), wi = sin_(a * (float)k);

            for (int i = k; i < n; i += len) {
                int j = i + len / 2;
                float xr = re[j] * wr - im[j] * wi, xi = re[j] * wi + im[j] * wr;

                re[j] = re[i] - xr;
                im[j] = im[i] - xi;
                re[i] += xr;
                im[i] += xi;
            }
        }
    }
}

static float db10(float r)              /* 10 log10(r) */
{
    return r > 0.0f ? 3.0103f * log2f_(r) : -99.0f;
}

/* the median of @a[0..n-1], which it reorders (Hoare's selection) */
static float median(float *a, int n)
{
    int lo = 0, hi = n - 1, k = n / 2;

    if (n <= 0)
        return 0.0f;
    while (lo < hi) {
        float p = a[(lo + hi) / 2];
        int i = lo, j = hi;

        while (i <= j) {
            while (a[i] < p)
                i++;
            while (a[j] > p)
                j--;
            if (i <= j) {
                float t = a[i]; a[i] = a[j]; a[j] = t;
                i++;
                j--;
            }
        }
        if (k <= j)
            hi = j;
        else if (k >= i)
            lo = i;
        else
            break;
    }
    return a[k];
}

/* the carrier: Hz from the tuned frequency, and its SNR in dB; -1 stopped */
static int coarse(float *hz, int *snr_db)
{
    uint32_t first;
    int peak = 0;
    float best = -1.0f, sum = 0.0f;
    int n_sum = 0;

    if (collect(COARSE_BLOCKS * NFFT, &first))
        return -1;
    memset(power, 0, sizeof power);
    for (int b = 0; b < COARSE_BLOCKS; b++) {
        for (int i = 0; i < NFFT; i++) {
            uint32_t at = (first + (uint32_t)(b * NFFT + i)) % RING;
            float w = 0.5f - 0.5f * cos_(wrap(2.0f * PI * (float)i / (float)NFFT));

            fre[i] = (float)ring_i[at] * w;
            fim[i] = (float)ring_q[at] * w;
        }
        fft(fre, fim, NFFT);
        for (int i = 0; i < NFFT; i++)
            power[i] += fre[i] * fre[i] + fim[i] * fim[i];
    }
    /* bin k is k x RATE / NFFT Hz, the negative ones at the top */
    int range = (int)(COARSE_HZ * NFFT / RATE);
    for (int k = -range; k <= range; k++) {
        float p = power[(k + NFFT) % NFFT];

        if (p > best) {
            best = p;
            peak = k;
        }
    }
    for (int k = -range; k <= range; k++) {
        if (k < peak - 4 || k > peak + 4) {
            sum += power[(k + NFFT) % NFFT];
            n_sum++;
        }
    }
    float a = power[(peak - 1 + NFFT) % NFFT], c = power[(peak + 1) % NFFT];
    float d = a - 2.0f * best + c, frac = d != 0.0f ? 0.5f * (a - c) / d : 0.0f;

    if (frac > 0.5f || frac < -0.5f)
        frac = 0.0f;
    *hz = ((float)peak + frac) * RATE / (float)NFFT;
    *snr_db = (int)db10(n_sum && sum > 0.0f ? best / (sum / (float)n_sum) : 1.0f);

    /* the marks: against the median bin of the search range, the carrier
     * left out (fre is free now), which modulation moves less than the mean */
    int n_med = 0;
    for (int k = -range; k <= range; k++)
        if (k < peak - 4 || k > peak + 4)
            fre[n_med++] = power[(k + NFFT) % NFFT];
    float noise = median(fre, n_med);
    static const int line_hz[4] = { -200, -100, 100, 200 };

    for (int l = 0; l < 4; l++) {
        float at = (float)peak + (float)line_hz[l] * (float)NFFT / RATE, top = 0.0f;
        int c = (int)(at + (at < 0 ? -0.5f : 0.5f));

        for (int k = c - MARK_BINS; k <= c + MARK_BINS; k++)
            if (power[(k + NFFT) % NFFT] > top)
                top = power[(k + NFFT) % NFFT];
        refcal.line_db[l] = noise > 0.0f ? (int)db10(top / noise) : 0;
    }
    return 0;
}

/* the station @st's mark in the last coarse(): 1 there, 0 not */
static int mark_ok(int st)
{
    int i = refcal_stations[st].mark_hz == 100 ? 1 : 0;    /* line_db[]: -200 -100 +100 +200 */
    int lo = refcal.line_db[i], hi = refcal.line_db[3 - i];

    if (refcal_stations[st].both)
        return lo >= REFCAL_MARK_DB && hi >= REFCAL_MARK_DB;
    return lo >= REFCAL_MARK_ONE_DB || hi >= REFCAL_MARK_ONE_DB;
}

/* the carrier's offset to a few mHz, from the coarse @f0; -1 stopped */
static int fine(float f0, float *hz)
{
    uint32_t first;
    float zr = 0.0f, zi = 0.0f, pr = 0.0f, pi = 0.0f, lr = 0.0f, li = 0.0f;
    float step = 2.0f * PI * f0 / RATE, ph = 0.0f;

    if (collect(FINE_N, &first))
        return -1;
    for (int n = 0; n < FINE_N; n++) {
        uint32_t at = (first + (uint32_t)n) % RING;
        float c = cos_(ph), s = sin_(ph), x = ring_i[at], y = ring_q[at];

        zr += x * c + y * s;            /* (x + jy) e^-j ph */
        zi += y * c - x * s;
        ph = wrap(ph + step);
        if ((n + 1) % FINE_BLOCK == 0) {
            if (n + 1 > FINE_BLOCK) {   /* z conj(the block before) */
                pr += zr * lr + zi * li;
                pi += zi * lr - zr * li;
            }
            lr = zr;
            li = zi;
            zr = zi = 0.0f;
        }
    }
    *hz = f0 + atan2_(pi, pr) * (RATE / FINE_BLOCK) / (2.0f * PI);
    return 0;
}

/* ------------------------------------------------------------ the run */

static uint32_t old_hz;
static int old_mode;

static int tune(int i, int settle_ms)
{
    refcal.station = i;
    changed();
    radio_request(refcal_stations[i].hz, RADIO_AM);
    return wait_ms(settle_ms);
}

/* every station's S-meter into refcal.level; -1 stopped */
static int scan(void)
{
    for (int i = 0; i < REFCAL_STATIONS; i++)
        refcal.level[i] = -1;
    for (int i = 0; i < REFCAL_STATIONS; i++) {
        int sum = 0, n = 0;

        refcal.scan_at = i;
        refcal.progress = i * 30 / REFCAL_STATIONS;
        message("Scanning %s", refcal_stations[i].name);
        radio_request(refcal_stations[i].hz, RADIO_AM);
        if (wait_ms(SCAN_SETTLE_MS))
            return -1;
        for (int t = 0; t < SCAN_READ_MS; t += 100) {
            if (radio.smeter >= 0) {
                sum += radio.smeter;
                n++;
            }
            if (wait_ms(100))
                return -1;
        }
        refcal.level[i] = n ? sum / n : 0;
        changed();
    }
    refcal.scan_at = -1;
    changed();
    return 0;
}

/* the station to use, strongest first, whose carrier stands clear with
 * the station's mark beside it; its coarse frequency in @f0. -1 none,
 * -2 stopped */
static int choose(float *f0)
{
    int tried[REFCAL_STATIONS] = { 0 };

    for (int k = 0; k < REFCAL_STATIONS; k++) {
        int best = -1, snr;

        for (int i = 0; i < REFCAL_STATIONS; i++)
            if (!tried[i] && refcal.level[i] >= 0 && (best < 0 || refcal.level[i] > refcal.level[best]))
                best = i;
        if (best < 0)
            break;
        tried[best] = 1;
        message("Trying %s", refcal_stations[best].name);
        if (tune(best, TUNE_SETTLE_MS + IQ_SETTLE_MS) || coarse(f0, &snr))
            return -2;
        refcal.snr_db = snr;
        changed();
        LOGI("%s: S %d, carrier %d mHz, %d dB; lines -200 %d, -100 %d, +100 %d, +200 %d dB",
             refcal_stations[best].name, refcal.level[best], (int)(*f0 * 1000.0f), snr,
             refcal.line_db[0], refcal.line_db[1], refcal.line_db[2], refcal.line_db[3]);
        if (snr >= MIN_SNR_DB && mark_ok(best))
            return best;
        if (snr >= MIN_SNR_DB)
            LOGI("%s: a carrier without the station's mark, not taken", refcal_stations[best].name);
        refcal.progress = 30 + k * 2;
    }
    return -1;
}

static int clamp_trim(int v)
{
    return v < 0 ? 0 : v > 0x1FF ? 0x1FF : v;
}

/* the measurements and trims at station @st; 0 done, -1 stopped, -2 failed */
static int calibrate(int st, float f0)
{
    float hz = (float)refcal_stations[st].hz, nominal = -hz * PPM_A_STEP * 1e-6f;   /* Hz a step */
    float off, last_off = 0.0f;
    int last_trim = -1, snr;

    for (int r = 0; r < ROUNDS; r++) {
        int trim = radio_ref, next;
        float slope = nominal;

        message("Measuring %s", refcal_stations[st].name);
        if (r && coarse(&f0, &snr))
            return -1;
        if (r) {
            refcal.snr_db = snr;
            if (snr < MIN_SNR_DB || !mark_ok(st)) {
                message("The station faded", 0);
                return -2;
            }
        }
        if (fine(f0, &off))
            return -1;
        refcal.round = r + 1;
        refcal.have = 1;
        refcal.off_mhz = (int)(off * 1000.0f + (off < 0 ? -0.5f : 0.5f));
        refcal.err_ppb = (int)(-off / hz * 1e9f);
        refcal.progress = 40 + (r + 1) * 12;
        changed();
        LOGI("round %d: trim %03x, offset %d mHz, %d ppb", r + 1, trim, refcal.off_mhz, refcal.err_ppb);
        if (refcal.err_ppb < REFCAL_GOOD_PPB && refcal.err_ppb > -REFCAL_GOOD_PPB)
            return 0;
        if (last_trim >= 0 && last_trim != trim) {
            float m = (off - last_off) / (float)(trim - last_trim);

            if (m / nominal > 0.3f && m / nominal < 3.0f)
                slope = m;              /* measured, and believable */
        }
        next = clamp_trim(trim - (int)(off / slope + (off / slope < 0 ? -0.5f : 0.5f)));
        if (next == trim)
            return 0;                   /* as near as the trim's step goes */
        last_trim = trim;
        last_off = off;
        radio_ref_trim(next);
        refcal.trim_new = radio_ref;
        changed();
        if (wait_ms(TRIM_SETTLE_MS))
            return -1;
    }
    return 0;                           /* the rounds used up: the best so far */
}

static void run(void)
{
    float f0;
    int st, r;

    old_hz = radio.hz;
    old_mode = radio.mode;
    refcal.trim_old = refcal.trim_new = radio_ref;
    refcal.have = refcal.round = refcal.progress = 0;
    refcal.station = -1;
    refcal.state = REFCAL_SCAN;
    changed();
    LOGI("start: trim %03x", radio_ref);

    r = scan();
    if (!r) {
        refcal.state = REFCAL_MEASURE;
        radio_want_fcal = 1;
        st = choose(&f0);
        if (st == -1) {
            message("No time station heard clearly", 0);
            r = -2;
        } else if (st < 0) {
            r = -1;
        } else {
            r = calibrate(st, f0);
        }
    }
    radio_want_fcal = 0;
    if (r == 0) {
        refcal_save();
        refcal.state = REFCAL_DONE;
        refcal.progress = 100;
        message("Done, saved", 0);
        LOGI("done: trim %03x -> %03x, %d ppb", refcal.trim_old, radio_ref, refcal.err_ppb);
    } else {
        radio_ref_trim(refcal.trim_old);    /* as it was */
        refcal.trim_new = radio_ref;
        refcal.state = r == -1 ? REFCAL_STOPPED : REFCAL_FAILED;
        if (r == -1 && stop_asked)
            message("Stopped", 0);
        LOGI("%s", refcal.msg);
    }
    radio_request(old_hz, old_mode);
    refcal.scan_at = -1;
    changed();
}

static volatile int measure_only;      /* refcal_measure(): no scan, no trim */

/* a carrier near the frequency the radio is on, measured as it is */
static void measure_here(void)
{
    float f0, off;
    int snr, r;

    refcal.station = -1;
    refcal.have = 0;
    refcal.progress = 0;
    refcal.trim_old = refcal.trim_new = radio_ref;  /* the page shows it unchanged */
    message("Measuring here", 0);
    radio_want_fcal = 1;
    r = wait_ms(IQ_SETTLE_MS);
    if (!r)
        r = coarse(&f0, &snr);
    if (!r) {
        refcal.snr_db = snr;
        r = fine(f0, &off);
    }
    radio_want_fcal = 0;
    if (!r) {
        refcal.have = 1;
        refcal.off_mhz = (int)(off * 1000.0f + (off < 0 ? -0.5f : 0.5f));
        refcal.err_ppb = radio.hz ? (int)(-off / (float)radio.hz * 1e9f) : 0;
        refcal.progress = 100;
        message("Measured", 0);
        LOGI("at %lu Hz, trim %03x: carrier %d mHz, %d dB, %d ppb", (unsigned long)radio.hz,
             radio_ref, refcal.off_mhz, snr, refcal.err_ppb);
    }
    refcal.state = r ? REFCAL_FAILED : REFCAL_DONE;
    changed();
}

static void refcal_task(void *arg)
{
    (void)arg;
    portTASK_USES_FLOATING_POINT();
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        stop_asked = 0;
        if (measure_only)
            measure_here();
        else
            run();
        measure_only = 0;
    }
}

/* ------------------------------------------------------------ the outside */

void refcal_init(void)
{
    scope_fcal_sample = on_sample;
    xTaskCreate(refcal_task, "refcal", 1024, 0, 1, &task);
}

int refcal_busy(void)
{
    return refcal.state == REFCAL_SCAN || refcal.state == REFCAL_MEASURE;
}

void refcal_start(void)
{
    if (!task || refcal_busy())
        return;
    refcal.state = REFCAL_SCAN;         /* busy at once, for the page */
    message("Starting", 0);
    xTaskNotifyGive(task);
}

void refcal_measure(void)
{
    if (!task || refcal_busy())
        return;
    measure_only = 1;
    refcal.state = REFCAL_MEASURE;
    message("Starting", 0);
    xTaskNotifyGive(task);
}

void refcal_stop(void)
{
    if (refcal_busy())
        stop_asked = 1;
}

void refcal_move(int steps)
{
    if (refcal_busy())
        return;
    radio_ref_trim(radio_ref + steps);
    refcal.trim_new = radio_ref;
    changed();
}

void refcal_save(void)
{
    struct settings s;

    settings_get(&s);
    s.ref_trim = (uint16_t)(radio_ref + 1);
    settings_set(&s);
    changed();
}

int refcal_saved(void)
{
    struct settings s;

    settings_get(&s);
    return s.ref_trim ? s.ref_trim - 1 : -1;
}
