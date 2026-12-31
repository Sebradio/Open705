#include "ft8.h"
#include "ft8_compat.h"

#ifndef FT8_HOST_TEST
#include "../drivers/gps.h"
#include "../drivers/radio.h"
#include "../fs/fat.h"
#include "../remote/remote.h"
#include "../rtos/settings.h"
#include "FreeRTOS.h"
#include "task.h"
#endif

#include "ft8/constants.h"
#include "ft8/decode.h"
#include "ft8/encode.h"
#include "ft8/message.h"
#include "fft/kiss_fftr.h"

#ifndef FT8_HOST_TEST
/* GCC may lower strcpy+strlen to stpcpy under -O2 */
char *stpcpy(char *dst, const char *src)
{
    while ((*dst = *src++) != '\0') dst++;
    return dst;
}
#endif

#define FT8_FS          12000
#define FT8_NFFT_MAX    3840
#define FT8_WF_MAG_MAX  172032
#define FT8_FFT_CFG_MAX 40960
#define FT8_WORKED_MAX  64
#define FT8_HEARD_MAX   64
#define FT8_HASH_MAX    256

#define FT_CFG_FILE     "FT8.CFG"
#define FT_LOG_FILE     "FTLOG.ADI"
#define FT_FILE_DATE    0x5B9E

/* ---- Static DSP / Waterfall buffers (zero malloc) ---- */
static uint8_t      wf_mag[FT8_WF_MAG_MAX];
static uint8_t      fft_cfg_buf[FT8_FFT_CFG_MAX];
static float        win_buf[FT8_NFFT_MAX];
static float        last_frame[FT8_NFFT_MAX];
static float        timedata[FT8_NFFT_MAX];
static kiss_fft_cpx freqdata[FT8_NFFT_MAX / 2 + 1];

static kiss_fftr_cfg   fft_cfg;
static ftx_waterfall_t wf;
static int   wf_block_size;
static int   wf_subblock_size;
static int   wf_nfft;
static int   wf_min_bin;
static int   wf_max_bin;
static float wf_sym_period;
static float sub_buf[960];
static int   sub_pos;
static int   cur_time_sub;
static int   decim_phase;
static int32_t decim_acc;
static uint32_t rx_cur_slot;
static int   wf_ready;
static uint32_t diag_cands, diag_blocks, diag_decodes;
static float    diag_rms;

/* ---- Callsign hash table for non-standard / compound calls ---- */
static struct {
    char     call[14];
    uint32_t hash22;
    uint8_t  used;
} hash_tab[FT8_HASH_MAX];
static int hash_next;

static void hash_save(const char *callsign, uint32_t n22)
{
    for (int i = 0; i < FT8_HASH_MAX; i++) {
        if (hash_tab[i].used && hash_tab[i].hash22 == n22) {
            strncpy(hash_tab[i].call, callsign, 13);
            hash_tab[i].call[13] = 0;
            return;
        }
    }
    int idx = hash_next;
    hash_next = (hash_next + 1) % FT8_HASH_MAX;
    strncpy(hash_tab[idx].call, callsign, 13);
    hash_tab[idx].call[13] = 0;
    hash_tab[idx].hash22 = n22;
    hash_tab[idx].used = 1;
}

static bool hash_lookup(ftx_callsign_hash_type_t type, uint32_t hash, char *callsign)
{
    uint32_t shift = (type == FTX_CALLSIGN_HASH_10_BITS) ? 12u
                   : (type == FTX_CALLSIGN_HASH_12_BITS) ? 10u : 0u;
    for (int i = 0; i < FT8_HASH_MAX; i++) {
        if (hash_tab[i].used && (hash_tab[i].hash22 >> shift) == hash) {
            strcpy(callsign, hash_tab[i].call);
            return true;
        }
    }
    callsign[0] = 0;
    return false;
}

static const ftx_callsign_hash_interface_t hash_if = {
    .lookup_hash = hash_lookup,
    .save_hash   = hash_save
};

/* ---- Heard grids cache (persists distance KM on report/73 frames) ---- */
static struct {
    char call[16];
    char grid[8];
} heard_grids[FT8_HEARD_MAX];
static int heard_next;

static void remember_grid(const char *call, const char *grid)
{
    if (!call || !call[0] || !grid || !grid[0]) return;
    for (int i = 0; i < FT8_HEARD_MAX; i++) {
        if (strcmp(heard_grids[i].call, call) == 0) {
            strncpy(heard_grids[i].grid, grid, 7);
            heard_grids[i].grid[7] = 0;
            return;
        }
    }
    strncpy(heard_grids[heard_next].call, call, 15);
    heard_grids[heard_next].call[15] = 0;
    strncpy(heard_grids[heard_next].grid, grid, 7);
    heard_grids[heard_next].grid[7] = 0;
    heard_next = (heard_next + 1) % FT8_HEARD_MAX;
}

static const char *lookup_heard_grid(const char *call)
{
    if (!call || !call[0]) return "";
    for (int i = 0; i < FT8_HEARD_MAX; i++) {
        if (strcmp(heard_grids[i].call, call) == 0)
            return heard_grids[i].grid;
    }
    return "";
}

/* ---- Decoded rows, worked calls & ADIF log ---- */
static struct ft8_rx_row    rx_rows[FT8_MAX_MSGS];
static int                  rx_row_n;
static uint32_t             rx_seq;

static char                 worked_calls[FT8_WORKED_MAX][16];
static int                  worked_n;

static struct ft8_log_entry qso_logs[FT8_MAX_LOG];
static int                  qso_log_n;
static volatile int         cfg_loaded;
static volatile int         cfg_dirty;
static volatile int         log_dirty;
static char                 pending_adif[256];
static volatile int         pending_adif_len;

/* ---- Operating state ---- */
static struct ft8_state_snap st = {
    .active        = 0,
    .is_ft4        = 0,
    .slot_parity   = 0,
    .auto_mode     = FT_AUTO_SEMI,
    .sort_order    = FT_SORT_FIRST,
    .max_tries     = 6,
    .tries         = 0,
    .cq_only       = 0,
    .use_gps_time  = 1,
    .tx_armed      = 0,
    .transmitting  = 0,
    .stage         = FT_STAGE_IDLE,
    .tx_hz         = 1500,
    .follow_rx_hz  = 0,
    .my_call       = "F4JGF",
    .my_grid       = "JN18",
    .target_snr    = -10,
    .rcvd_snr      = -10,
};

static uint8_t  man_utc_set;
static uint32_t man_utc_base_sec;
static uint32_t man_utc_base_ms;
static uint8_t  gps_last_ss = 255;
static uint32_t gps_sec_ms;
static uint32_t last_rx_audio_ms;
static uint32_t tx_fired_slot = 0xFFFFFFFFu;

/* Auto slot-boundary detector when no GPS/manual UTC is available */
#define SYNC_BINS 75
static float    sync_env[SYNC_BINS]; /* 200 ms bins over 15s (or 100 ms over 7.5s) */
static uint32_t sync_bin_acc_cnt;
static float    sync_bin_acc_e;
static int      sync_bin_idx;
static uint32_t sync_slots_seen;
static int      auto_synced;

/* ---- TX GFSK state ---- */
#define GFSK_K 5.336446f
static uint8_t  tx_tones[FT4_NN];
static int      tx_n_sym;
static int      tx_spsym;       /* samples per symbol at 24000 Hz */
static int      tx_total_samp;
static int      tx_pos_samp;
static float    tx_phase;
static float    tx_f0_hz;
static float    tx_bt;
static int      tx_on_flag;
static int      tx_stop_flag;

static uint32_t now_ms(void)
{
#ifdef FT8_HOST_TEST
    return 0;
#else
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
#endif
}

static int is_grid4(const char *s)
{
    if (!s || strlen(s) < 4) return 0;
    char a = (char)toupper((unsigned char)s[0]);
    char b = (char)toupper((unsigned char)s[1]);
    char c = s[2], d = s[3];
    if (a < 'A' || a > 'R' || b < 'A' || b > 'R') return 0;
    if (c < '0' || c > '9' || d < '0' || d > '9') return 0;
    if (a == 'R' && b == 'R' && c == '7' && d == '3') return 0;
    if (s[4] && s[4] != ' ') {
        char e = (char)toupper((unsigned char)s[4]);
        char f = (char)toupper((unsigned char)s[5]);
        if (e < 'A' || e > 'X' || f < 'A' || f > 'X') return 0;
    }
    return 1;
}

static int is_worked(const char *call)
{
    if (!call || !call[0]) return 0;
    for (int i = 0; i < worked_n; i++)
        if (strcmp(worked_calls[i], call) == 0) return 1;
    return 0;
}

static void mark_worked(const char *call)
{
    if (!call || !call[0] || is_worked(call)) return;
    if (worked_n < FT8_WORKED_MAX) {
        strncpy(worked_calls[worked_n], call, 15);
        worked_calls[worked_n][15] = 0;
        worked_n++;
    }
}

static void record_qso_adif(void)
{
    if (!st.target_call[0]) return;
    mark_worked(st.target_call);

    struct ft8_log_entry e;
    memset(&e, 0, sizeof(e));
#ifndef FT8_HOST_TEST
    if (gps.on && gps.time_ok && gps.year >= 2020) {
        format(e.date, sizeof(e.date), "%04d%02d%02d",
               gps.year, gps.month, gps.day);
    } else
#endif
    {
        strcpy(e.date, "20261230");
    }
    format(e.time, sizeof(e.time), "%02u%02u%02u", st.utc_hh, st.utc_mm, st.utc_ss);
    strncpy(e.call, st.target_call, 15);
    strncpy(e.grid, st.target_grid[0] ? st.target_grid : lookup_heard_grid(st.target_call), 7);
    strcpy(e.mode, st.is_ft4 ? "FT4" : "FT8");
#ifndef FT8_HOST_TEST
    e.freq_hz = radio.hz;
#else
    e.freq_hz = 14074000u;
#endif
    e.rst_sent = st.target_snr;
    e.rst_rcvd = st.rcvd_snr;

    if (qso_log_n < FT8_MAX_LOG) qso_log_n++;
    for (int i = qso_log_n - 1; i > 0; i--)
        qso_logs[i] = qso_logs[i - 1];
    qso_logs[0] = e;

    uint32_t mhz = e.freq_hz / 1000000u;
    uint32_t dec = e.freq_hz % 1000000u;
    char fstr[20];
    format(fstr, sizeof(fstr), "%lu.%06lu", (unsigned long)mhz, (unsigned long)dec);

    char rec[240];
    int n = format(rec, sizeof(rec),
        "<call:%u>%s <gridsquare:%u>%s <mode:%u>%s <rst_sent:3>%+03d <rst_rcvd:3>%+03d "
        "<qso_date:8>%s <time_on:6>%s <freq:%u>%s <station_callsign:%u>%s <my_gridsquare:%u>%s <eor>\n",
        (unsigned)strlen(e.call), e.call,
        (unsigned)strlen(e.grid), e.grid,
        (unsigned)strlen(e.mode), e.mode,
        (int)e.rst_sent, (int)e.rst_rcvd,
        e.date, e.time,
        (unsigned)strlen(fstr), fstr,
        (unsigned)strlen(st.my_call), st.my_call,
        (unsigned)strlen(st.my_grid), st.my_grid);
    if (n > 0 && n < (int)sizeof(pending_adif)) {
        memcpy(pending_adif, rec, (unsigned)n + 1);
        pending_adif_len = n;
        log_dirty = 1;
    }
}

static int get_utc_clock(uint8_t *hh, uint8_t *mm, uint8_t *ss, uint16_t *ms)
{
    uint32_t t = now_ms();
#ifndef FT8_HOST_TEST
    if (st.use_gps_time && gps.on && gps.time_ok) {
        if (gps.ss != gps_last_ss) {
            gps_last_ss = (uint8_t)gps.ss;
            gps_sec_ms = t;
        }
        uint32_t sub = t - gps_sec_ms;
        if (sub >= 1000u) sub = 999u;
        *hh = (uint8_t)gps.hh;
        *mm = (uint8_t)gps.mm;
        *ss = (uint8_t)gps.ss;
        *ms = (uint16_t)sub;
        return 1;
    }
#endif
    if (man_utc_set) {
        uint32_t tot = (man_utc_base_sec * 1000u + (t - man_utc_base_ms)) % 86400000u;
        uint32_t sec = tot / 1000u;
        *hh = (uint8_t)(sec / 3600u);
        *mm = (uint8_t)((sec / 60u) % 60u);
        *ss = (uint8_t)(sec % 60u);
        *ms = (uint16_t)(tot % 1000u);
        return 1;
    }
    if (auto_synced) {
        uint32_t tot = (man_utc_base_sec * 1000u + (t - man_utc_base_ms)) % 86400000u;
        uint32_t sec = tot / 1000u;
        *hh = (uint8_t)(sec / 3600u);
        *mm = (uint8_t)((sec / 60u) % 60u);
        *ss = (uint8_t)(sec % 60u);
        *ms = (uint16_t)(tot % 1000u);
        return 1;
    }
    uint32_t tot = t % 86400000u;
    uint32_t sec = tot / 1000u;
    *hh = (uint8_t)(sec / 3600u);
    *mm = (uint8_t)((sec / 60u) % 60u);
    *ss = (uint8_t)(sec % 60u);
    *ms = (uint16_t)(tot % 1000u);
    return 0;
}

static uint32_t slot_from_utc(uint8_t hh, uint8_t mm, uint8_t ss, uint16_t ms,
                              int is_ft4, uint16_t *pct, uint16_t *rem_ds)
{
    uint32_t day_ms = ((uint32_t)hh * 3600u + (uint32_t)mm * 60u + (uint32_t)ss) * 1000u + ms;
    uint32_t period = is_ft4 ? 7500u : 15000u;
    uint32_t in_slot = day_ms % period;
    if (pct) *pct = (uint16_t)((in_slot * 1000u) / period);
    if (rem_ds) *rem_ds = (uint16_t)((period - in_slot) / 100u);
    return day_ms / period;
}

static void build_tx_message(void)
{
    switch (st.stage) {
    case FT_STAGE_CQ:
        format(st.tx_msg, sizeof(st.tx_msg), "CQ %s %s", st.my_call, st.my_grid);
        break;
    case FT_STAGE_GRID:
        format(st.tx_msg, sizeof(st.tx_msg), "%s %s %s", st.target_call, st.my_call, st.my_grid);
        break;
    case FT_STAGE_REPORT:
        format(st.tx_msg, sizeof(st.tx_msg), "%s %s %+03d", st.target_call, st.my_call, (int)st.target_snr);
        break;
    case FT_STAGE_R_REPORT:
        format(st.tx_msg, sizeof(st.tx_msg), "%s %s R%+03d", st.target_call, st.my_call, (int)st.target_snr);
        break;
    case FT_STAGE_RR73:
        format(st.tx_msg, sizeof(st.tx_msg), "%s %s RR73", st.target_call, st.my_call);
        break;
    case FT_STAGE_73:
        format(st.tx_msg, sizeof(st.tx_msg), "%s %s 73", st.target_call, st.my_call);
        break;
    default:
        st.tx_msg[0] = 0;
        break;
    }
}

/* ---- Exact monitor.c waterfall setup (time_osr=2, freq_osr=2) ---- */
static void wf_setup(int is_ft4)
{
    wf_sym_period = is_ft4 ? FT4_SYMBOL_PERIOD : FT8_SYMBOL_PERIOD;
    float slot_time = is_ft4 ? FT4_SLOT_TIME : FT8_SLOT_TIME;
    wf.time_osr = 2;
    wf.freq_osr = 2;
    wf.protocol = is_ft4 ? FTX_PROTOCOL_FT4 : FTX_PROTOCOL_FT8;

    wf_block_size = (int)((float)FT8_FS * wf_sym_period + 0.5f);      /* 1920 or 576 */
    wf_subblock_size = wf_block_size / wf.time_osr;                   /* 960 or 288 */
    wf_nfft = wf_block_size * wf.freq_osr;                            /* 3840 or 1152 */
    wf_min_bin = (int)(200.0f * wf_sym_period);                       /* 32 or 9 */
    wf_max_bin = (int)(3000.0f * wf_sym_period) + 1;                  /* 481 or 145 */

    wf.num_bins = wf_max_bin - wf_min_bin;
    wf.max_blocks = (int)(slot_time / wf_sym_period);
    wf.num_blocks = 0;
    wf.block_stride = wf.time_osr * wf.freq_osr * wf.num_bins;
    wf.mag = wf_mag;

    float fft_norm = 2.0f / (float)wf_nfft;
    for (int i = 0; i < wf_nfft; i++) {
        float x = sinf(PI_F * (float)i / (float)wf_nfft);
        win_buf[i] = fft_norm * x * x;
    }
    memset(last_frame, 0, sizeof(last_frame));
    sub_pos = 0;
    cur_time_sub = 0;

    size_t work_sz = sizeof(fft_cfg_buf);
    fft_cfg = kiss_fftr_alloc(wf_nfft, 0, fft_cfg_buf, &work_sz);
    wf_ready = (fft_cfg != NULL);
}

static void wf_push_subblock(const float *sub)
{
    if (!wf_ready || wf.num_blocks >= wf.max_blocks) return;

    int shift = wf_nfft - wf_subblock_size;
    memmove(last_frame, last_frame + wf_subblock_size, (unsigned)shift * sizeof(float));
    memcpy(last_frame + shift, sub, (unsigned)wf_subblock_size * sizeof(float));

    for (int i = 0; i < wf_nfft; i++)
        timedata[i] = win_buf[i] * last_frame[i];

    kiss_fftr(fft_cfg, timedata, freqdata);

    int offset = wf.num_blocks * wf.block_stride +
                 cur_time_sub * (wf.freq_osr * wf.num_bins);

    for (int freq_sub = 0; freq_sub < wf.freq_osr; freq_sub++) {
        for (int bin = wf_min_bin; bin < wf_max_bin; bin++) {
            int src_bin = bin * wf.freq_osr + freq_sub;
            float re = freqdata[src_bin].r;
            float im = freqdata[src_bin].i;
            float mag2 = re * re + im * im;
            float db = 10.0f * log10f(1e-12f + mag2);
            int scaled = (int)(2.0f * db + 240.0f);
            if (scaled < 0) scaled = 0;
            if (scaled > 255) scaled = 255;
            wf.mag[offset++] = (uint8_t)scaled;
        }
    }

    if (++cur_time_sub >= wf.time_osr) {
        cur_time_sub = 0;
        wf.num_blocks++;
    }
}

static void parse_decoded_text(const char *text, char *sender_out, char *grid_out,
                               int *is_cq, int *is_to_me, int *parsed_rpt, int *has_rpt)
{
    char tok[4][20];
    int nt = 0, i = 0, len = (int)strlen(text);
    sender_out[0] = 0;
    grid_out[0] = 0;
    *is_cq = 0;
    *is_to_me = 0;
    *has_rpt = 0;
    *parsed_rpt = 0;

    while (i < len && nt < 4) {
        while (i < len && text[i] == ' ') i++;
        if (i >= len) break;
        int j = 0;
        while (i < len && text[i] != ' ' && j < 19)
            tok[nt][j++] = text[i++];
        tok[nt][j] = 0;
        nt++;
    }
    if (nt < 2) return;

    if (strcmp(tok[0], "CQ") == 0) {
        *is_cq = 1;
        /* Check CQ modifier: CQ DX / CQ POTA / CQ EU / CQ 290 vs CQ CALL GRID */
        int has_mod = 0;
        if (nt >= 3) {
            int l1 = (int)strlen(tok[1]);
            int all_alpha = 1, all_digit = 1;
            for (int k = 0; k < l1; k++) {
                if (!isalpha((unsigned char)tok[1][k])) all_alpha = 0;
                if (!isdigit((unsigned char)tok[1][k])) all_digit = 0;
            }
            if ((all_alpha && l1 <= 4) || (all_digit && l1 == 3))
                has_mod = 1;
        }
        int ci = has_mod ? 2 : 1;
        if (ci < nt) {
            strncpy(sender_out, tok[ci], 15);
            sender_out[15] = 0;
        }
        if (ci + 1 < nt && is_grid4(tok[ci + 1])) {
            strncpy(grid_out, tok[ci + 1], 7);
            grid_out[7] = 0;
        }
    } else {
        char t0_clean[20];
        const char *p0 = tok[0][0] == '<' ? tok[0] + 1 : tok[0];
        int k = 0;
        while (p0[k] && p0[k] != '>' && k < 19) { t0_clean[k] = p0[k]; k++; }
        t0_clean[k] = 0;
        if (st.my_call[0] && strcmp(t0_clean, st.my_call) == 0)
            *is_to_me = 1;

        const char *p1 = tok[1][0] == '<' ? tok[1] + 1 : tok[1];
        k = 0;
        while (p1[k] && p1[k] != '>' && k < 15) { sender_out[k] = p1[k]; k++; }
        sender_out[k] = 0;

        if (nt >= 3) {
            if (is_grid4(tok[2])) {
                strncpy(grid_out, tok[2], 7);
                grid_out[7] = 0;
            } else if (tok[2][0] == '+' || tok[2][0] == '-') {
                *parsed_rpt = atoi(tok[2]);
                *has_rpt = 1;
            } else if (tok[2][0] == 'R' && (tok[2][1] == '+' || tok[2][1] == '-')) {
                *parsed_rpt = atoi(tok[2] + 1);
                *has_rpt = 1;
            }
        }
    }
}

static int estimate_snr_db(const ftx_candidate_t *cand)
{
    /* Compute average noise floor across waterfall bins in middle block vs candidate score */
    int mid_blk = wf.num_blocks / 2;
    int base = mid_blk * wf.block_stride;
    int sum = 0;
    for (int b = 0; b < wf.num_bins; b++)
        sum += wf.mag[base + b];
    float noise_db = ((float)sum / (float)(wf.num_bins > 0 ? wf.num_bins : 1)) * 0.5f - 120.0f;

    /* Measure peak tone magnitude in candidate's 8-tone passband over first 7 sync symbols */
    int peak_sum = 0, peak_n = 0;
    for (int s = 0; s < 7; s++) {
        int blk = cand->time_offset + s;
        if (blk < 0 || blk >= wf.num_blocks) continue;
        int off = blk * wf.block_stride +
                  cand->time_sub * (wf.freq_osr * wf.num_bins) +
                  cand->freq_sub * wf.num_bins + cand->freq_offset;
        int best = 0;
        for (int t = 0; t < 8 && cand->freq_offset + t < wf.num_bins; t++) {
            int v = wf.mag[off + t];
            if (v > best) best = v;
        }
        peak_sum += best;
        peak_n++;
    }
    if (peak_n == 0) return -20;
    float sig_db = ((float)peak_sum / (float)peak_n) * 0.5f - 120.0f;
    /* Convert 6.25 Hz (or 20.83 Hz) bin SNR to standard 2500 Hz WSJT-X SNR */
    float bw_corr = st.is_ft4 ? 20.8f : 26.0f;
    int snr = (int)roundf((sig_db - noise_db) - bw_corr + 3.0f);
    if (snr < -24) snr = -24;
    if (snr > 24) snr = 24;
    return snr;
}

static void sequencer_after_slot(uint32_t slot)
{
    if (!st.tx_armed && st.auto_mode != FT_AUTO_AUTO) return;

    /* First check replies directed to us in this just-decoded slot */
    for (int i = 0; i < rx_row_n; i++) {
        const struct ft8_rx_row *r = &rx_rows[i];
        if (r->slot != slot) break;
        if (!r->is_to_me) continue;

        /* Find last word */
        const char *last = r->text;
        for (const char *p = r->text; *p; p++)
            if (*p == ' ' && p[1] && p[1] != ' ') last = p + 1;

        if (st.stage == FT_STAGE_CQ && r->call[0]) {
            if (st.auto_mode == FT_AUTO_MANUEL) continue;
            /* Pick best caller if AUTO, or first caller in SEMI */
            strncpy(st.target_call, r->call, 15);
            st.target_call[15] = 0;
            strncpy(st.target_grid, r->grid, 7);
            st.target_grid[7] = 0;
            st.target_snr = r->snr;
            if (st.follow_rx_hz) st.tx_hz = r->freq_hz;
            strncpy(st.last_rx_msg, r->text, sizeof(st.last_rx_msg) - 1);
            st.tries = 0;
            if (last[0] == '+' || last[0] == '-') {
                st.rcvd_snr = (int16_t)atoi(last);
                st.stage = FT_STAGE_R_REPORT;
            } else {
                st.stage = FT_STAGE_REPORT;
            }
            build_tx_message();
            st.tx_armed = 1;
            return;
        }

        if (strcmp(r->call, st.target_call) != 0) continue;
        strncpy(st.last_rx_msg, r->text, sizeof(st.last_rx_msg) - 1);
        st.target_snr = r->snr;

        if (st.auto_mode == FT_AUTO_MANUEL) return;

        if (st.stage == FT_STAGE_GRID && (last[0] == '+' || last[0] == '-')) {
            st.rcvd_snr = (int16_t)atoi(last);
            st.stage = FT_STAGE_R_REPORT;
            st.tries = 0;
            build_tx_message();
            st.tx_armed = 1;
            return;
        }
        if (st.stage == FT_STAGE_REPORT && last[0] == 'R' && (last[1] == '+' || last[1] == '-')) {
            st.rcvd_snr = (int16_t)atoi(last + 1);
            st.stage = FT_STAGE_RR73;
            st.tries = 0;
            build_tx_message();
            st.tx_armed = 1;
            record_qso_adif();
            return;
        }
        if (st.stage == FT_STAGE_R_REPORT &&
            (strcmp(last, "RR73") == 0 || strcmp(last, "RRR") == 0 || strcmp(last, "73") == 0)) {
            record_qso_adif();
            st.stage = FT_STAGE_73;
            st.tries = 0;
            build_tx_message();
            st.tx_armed = 1;
            return;
        }
        if (st.stage == FT_STAGE_RR73 && strcmp(last, "73") == 0) {
            if (st.auto_mode == FT_AUTO_AUTO) {
                st.stage = FT_STAGE_CQ;
                st.target_call[0] = 0;
                st.tries = 0;
                build_tx_message();
                st.tx_armed = 1;
            } else {
                st.stage = FT_STAGE_IDLE;
                st.tx_armed = 0;
            }
            return;
        }
    }

    /* In full AUTO mode while IDLE or calling CQ: optionally pick an unworked CQ matching sort_order */
    if (st.auto_mode == FT_AUTO_AUTO && st.tx_armed && st.stage == FT_STAGE_IDLE) {
        int best_i = -1;
        int32_t best_score = -999999;
        for (int i = 0; i < rx_row_n; i++) {
            const struct ft8_rx_row *r = &rx_rows[i];
            if (r->slot != slot) break;
            if (!r->is_cq || r->worked || !r->call[0]) continue;
            if (strcmp(r->call, st.my_call) == 0) continue;
            int32_t sc = 0;
            if (st.sort_order == FT_SORT_FIRST) sc = 1000 - i;
            else if (st.sort_order == FT_SORT_STRONG) sc = r->snr;
            else if (st.sort_order == FT_SORT_NEAR) sc = (r->dist_km >= 0) ? -r->dist_km : -99999;
            else if (st.sort_order == FT_SORT_DX) sc = (r->dist_km >= 0) ? r->dist_km : -99999;
            if (best_i < 0 || sc > best_score) {
                best_i = i;
                best_score = sc;
            }
        }
        if (best_i >= 0) {
            const struct ft8_rx_row *c = &rx_rows[best_i];
            strncpy(st.target_call, c->call, 15);
            st.target_call[15] = 0;
            strncpy(st.target_grid, c->grid, 7);
            st.target_grid[7] = 0;
            st.target_snr = c->snr;
            st.slot_parity = (uint8_t)((c->slot & 1u) ^ 1u);
            if (st.follow_rx_hz) st.tx_hz = c->freq_hz;
            st.stage = FT_STAGE_GRID;
            st.tries = 0;
            build_tx_message();
            st.tx_armed = 1;
        }
    }
}

void ft8_force_decode_slot(uint32_t slot)
{
    diag_blocks = (uint32_t)wf.num_blocks;
    int min_blk = st.is_ft4 ? 65 : 52;
    if (wf.num_blocks < min_blk) {
        wf.num_blocks = 0;
        cur_time_sub = 0;
        return;
    }

    ftx_candidate_t cands[24];
    int n_cand = ftx_find_candidates(&wf, 24, cands, 12);
    diag_cands = (uint32_t)n_cand;

    /* Temporary batch to sort by frequency / arrival nicely */
    struct ft8_rx_row batch[24];
    int nb = 0;

    for (int i = 0; i < n_cand && nb < 24; i++) {
        ftx_message_t msg;
        ftx_decode_status_t dst;
        if (!ftx_decode_candidate(&wf, &cands[i], 15, &msg, &dst))
            continue;

        char text[44];
        ftx_message_offsets_t offsets;
        memset(text, 0, sizeof(text));
        memset(&offsets, 0, sizeof(offsets));
        if (ftx_message_decode(&msg, (ftx_callsign_hash_interface_t *)&hash_if, text, &offsets) != FTX_MESSAGE_RC_OK && !text[0])
            continue;
        if (!text[0]) continue;

        int dup = 0;
        for (int k = 0; k < nb; k++) {
            if (strcmp(batch[k].text, text) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        float f_hz = ((float)(wf_min_bin + cands[i].freq_offset) +
                      (float)cands[i].freq_sub / (float)wf.freq_osr) / wf_sym_period;

        struct ft8_rx_row row;
        memset(&row, 0, sizeof(row));
        row.seq = ++rx_seq;
        row.slot = slot;
        row.snr = (int16_t)estimate_snr_db(&cands[i]);
        row.freq_hz = (uint16_t)(f_hz + 0.5f);
        row.is_ft4 = st.is_ft4;
        strncpy(row.text, text, sizeof(row.text) - 1);

        int cq = 0, to_me = 0, rpt = 0, has_rpt = 0;
        parse_decoded_text(text, row.call, row.grid, &cq, &to_me, &rpt, &has_rpt);
        row.is_cq = (uint8_t)cq;
        row.is_to_me = (uint8_t)to_me;
        row.worked = (uint8_t)is_worked(row.call);

        if (row.grid[0])
            remember_grid(row.call, row.grid);
        const char *eff_grid = row.grid[0] ? row.grid : lookup_heard_grid(row.call);

        ft_dxcc_lookup(row.call, &row.dxcc);

        int has_gps = 0;
        int32_t my_lat = 0, my_lon = 0;
#ifndef FT8_HOST_TEST
        if (gps.on && gps.fix) {
            has_gps = 1;
            my_lat = gps.lat_e6;
            my_lon = gps.lon_e6;
        }
#endif
        row.dist_km = (int16_t)ft_distance_km(has_gps, my_lat, my_lon, st.my_grid, eff_grid);
        batch[nb++] = row;
    }

    /* Sort batch: messages to me first, then CQ by SNR descending, then others */
    for (int i = 0; i < nb - 1; i++) {
        for (int j = i + 1; j < nb; j++) {
            int pri_i = batch[i].is_to_me ? 2 : (batch[i].is_cq ? 1 : 0);
            int pri_j = batch[j].is_to_me ? 2 : (batch[j].is_cq ? 1 : 0);
            if (pri_j > pri_i || (pri_j == pri_i && batch[j].snr > batch[i].snr)) {
                struct ft8_rx_row tmp = batch[i];
                batch[i] = batch[j];
                batch[j] = tmp;
            }
        }
    }

    /* Insert into rx_rows (newest batch at top, preserving batch order) */
    if (nb > 0) {
        int keep = rx_row_n;
        if (keep + nb > FT8_MAX_MSGS)
            keep = FT8_MAX_MSGS - nb;
        if (keep > 0)
            memmove(&rx_rows[nb], &rx_rows[0], (unsigned)keep * sizeof(rx_rows[0]));
        for (int i = 0; i < nb; i++)
            rx_rows[i] = batch[i];
        rx_row_n = keep + nb;
        st.rx_total += (uint32_t)nb;
        diag_decodes += (uint32_t)nb;
    } else if (!man_utc_set && !(gps.on && gps.time_ok)) {
        /* If 0 decodes and no GPS/manual clock, allow auto-sync to re-evaluate slot edge */
        auto_synced = 0;
        sync_slots_seen = 0;
    }

    wf.num_blocks = 0;
    cur_time_sub = 0;
    memset(last_frame, 0, sizeof(last_frame));
    sub_pos = 0;

    sequencer_after_slot(slot);
}

/* ---- dv_mode callbacks ---- */
static void ft8_rx_start(void)
{
    wf_setup(st.is_ft4);
    decim_phase = 0;
    decim_acc = 0;
    uint8_t hh, mm, ss;
    uint16_t ms;
    get_utc_clock(&hh, &mm, &ss, &ms);
    rx_cur_slot = slot_from_utc(hh, mm, ss, ms, st.is_ft4, NULL, NULL);
}

static void ft8_rx_samples(const int16_t *x, int n)
{
    last_rx_audio_ms = now_ms();

    uint8_t hh, mm, ss;
    uint16_t ms;
    get_utc_clock(&hh, &mm, &ss, &ms);
    uint32_t slot = slot_from_utc(hh, mm, ss, ms, st.is_ft4, NULL, NULL);

    if (slot != rx_cur_slot) {
        ft8_force_decode_slot(rx_cur_slot);
        rx_cur_slot = slot;
    }

    for (int i = 0; i < n; i++) {
        decim_acc += x[i];
        if (++decim_phase >= 2) {
            float s = (float)decim_acc * (0.5f / 32768.0f);
            diag_rms = 0.999f * diag_rms + 0.001f * (s < 0.0f ? -s : s);
            decim_acc = 0;
            decim_phase = 0;

            /* Track 200ms (FT8) or 100ms (FT4) energy bins to auto-find the quiet slot gap when GPS is absent */
            if (!st.utc_valid && !auto_synced) {
                uint32_t bin_samp = st.is_ft4 ? 1200u : 2400u; /* 100ms / 200ms @ 12kHz */
                sync_bin_acc_e += s * s;
                if (++sync_bin_acc_cnt >= bin_samp) {
                    sync_env[sync_bin_idx] = 0.6f * sync_env[sync_bin_idx] + 0.4f * sync_bin_acc_e;
                    sync_bin_acc_e = 0.0f;
                    sync_bin_acc_cnt = 0;
                    if (++sync_bin_idx >= SYNC_BINS) {
                        sync_bin_idx = 0;
                        if (++sync_slots_seen >= 1 && st.rx_total == 0) {
                            /* Find quietest 8-bin (1.6s / 0.8s) gap -> end of gap is start of next slot */
                            int best_end = 0;
                            float best_e = 1e30f;
                            for (int b = 0; b < SYNC_BINS; b++) {
                                float sum_e = 0.0f;
                                for (int k = 0; k < 8; k++)
                                    sum_e += sync_env[(b + SYNC_BINS - k) % SYNC_BINS];
                                if (sum_e < best_e) {
                                    best_e = sum_e;
                                    best_end = (b + 1) % SYNC_BINS;
                                }
                            }
                            /* Shift clock so that current bin (0) aligns with (SYNC_BINS - best_end) bins into slot */
                            uint32_t period_ms = st.is_ft4 ? 7500u : 15000u;
                            uint32_t offset_ms = (uint32_t)((SYNC_BINS - best_end) % SYNC_BINS) * (period_ms / SYNC_BINS);
                            man_utc_base_sec = offset_ms / 1000u;
                            man_utc_base_ms = now_ms() - (offset_ms % 1000u);
                            auto_synced = 1;
                            wf.num_blocks = 0;
                            cur_time_sub = 0;
                            sub_pos = 0;
                        }
                    }
                }
            }

            sub_buf[sub_pos++] = s;
            if (sub_pos >= wf_subblock_size) {
                wf_push_subblock(sub_buf);
                sub_pos = 0;
            }
        }
    }
}

static void ft8_tx_start(void)
{
    ftx_message_t msg;
    memset(&msg, 0, sizeof(msg));
    if (!st.tx_msg[0]) {
        st.stage = FT_STAGE_CQ;
        build_tx_message();
    }
    if (ftx_message_encode(&msg, (ftx_callsign_hash_interface_t *)&hash_if, st.tx_msg) != FTX_MESSAGE_RC_OK) {
        ftx_message_encode(&msg, (ftx_callsign_hash_interface_t *)&hash_if, "CQ F4JGF JN18");
    }

    if (st.is_ft4) {
        ft4_encode(msg.payload, tx_tones);
        tx_n_sym = FT4_NN;
        tx_spsym = 1152;          /* 0.048 * 24000 */
        tx_bt = 1.0f;
    } else {
        ft8_encode(msg.payload, tx_tones);
        tx_n_sym = FT8_NN;
        tx_spsym = 3840;          /* 0.160 * 24000 */
        tx_bt = 2.0f;
    }
    tx_total_samp = tx_n_sym * tx_spsym;
    tx_pos_samp = 0;
    tx_phase = 0.0f;
    tx_f0_hz = (float)st.tx_hz;
    tx_on_flag = 1;
    tx_stop_flag = 0;
    st.transmitting = 1;
    st.tx_total++;
    st.tries++;
}

static int ft8_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    (void)mic;
    if (!tx_on_flag || tx_stop_flag || tx_pos_samp >= tx_total_samp) {
        for (int i = 0; i < LINK_TX_PER; i++) out[i] = 0;
        tx_on_flag = 0;
        st.transmitting = 0;
        return 0;
    }

    const int ramp_n = 144; /* 6 ms smooth cosine ramp at 24 kHz */
    const float dphi_base = 2.0f * PI_F * tx_f0_hz / (float)LINK_RATE;
    const float dphi_sym  = 2.0f * PI_F / (float)tx_spsym;

    for (int i = 0; i < LINK_TX_PER; i++) {
        if (tx_pos_samp >= tx_total_samp) {
            out[i] = 0;
            continue;
        }
        int sym = tx_pos_samp / tx_spsym;
        float t_sym = (float)tx_pos_samp / (float)tx_spsym; /* 0 .. tx_n_sym */

        /* Exact 3-symbol Gaussian frequency shaping via erff */
        float tone_sum = 0.0f;
        for (int j = sym - 1; j <= sym + 1; j++) {
            int jj = j < 0 ? 0 : (j >= tx_n_sym ? tx_n_sym - 1 : j);
            float dt = t_sym - ((float)j + 0.5f);
            float p = 0.5f * (erff(GFSK_K * tx_bt * (dt + 0.5f)) -
                              erff(GFSK_K * tx_bt * (dt - 0.5f)));
            tone_sum += (float)tx_tones[jj] * p;
        }

        tx_phase += dphi_base + dphi_sym * tone_sum;
        if (tx_phase > PI_F) tx_phase -= 2.0f * PI_F;

        float env = 1.0f;
        if (tx_pos_samp < ramp_n) {
            env = 0.5f * (1.0f - cosf(PI_F * (float)tx_pos_samp / (float)ramp_n));
        } else if (tx_total_samp - tx_pos_samp < ramp_n) {
            int rem = tx_total_samp - tx_pos_samp;
            env = 0.5f * (1.0f - cosf(PI_F * (float)rem / (float)ramp_n));
        }

        out[i] = (int16_t)(24000.0f * env * sinf(tx_phase));
        tx_pos_samp++;
    }

    if (tx_pos_samp >= tx_total_samp) {
        tx_on_flag = 0;
        st.transmitting = 0;
        return 0;
    }
    return 1;
}

static void ft8_tx_stop(void)
{
    tx_stop_flag = 1;
    tx_on_flag = 0;
    st.transmitting = 0;
}

const struct dv_mode dv_ft8 = {
    "FT8",
    ft8_rx_start,
    ft8_rx_samples,
    ft8_tx_start,
    ft8_tx_sample,
    ft8_tx_stop,
};

void ft8_diag_str(char *out, int size)
{
    format(out, size, "FT8: active=%u ft4=%u utc_ok=%u auto=%u %02u:%02u:%02u slot=%lu blk=%lu cands=%lu dec=%lu rms=%d",
           (unsigned)st.active, (unsigned)st.is_ft4, (unsigned)st.utc_valid, (unsigned)auto_synced,
           (unsigned)st.utc_hh, (unsigned)st.utc_mm, (unsigned)st.utc_ss,
           (unsigned long)st.cur_slot, (unsigned long)diag_blocks,
           (unsigned long)diag_cands, (unsigned long)diag_decodes, (int)(diag_rms * 10000.0f));
}
void ft8_set_active(int on, int is_ft4)
{
#ifndef FT8_HOST_TEST
    if (on && !cfg_loaded) {
        struct settings s;
        settings_get(&s);
        if (s.my_call[0]) {
            strncpy(st.my_call, s.my_call, 15);
            st.my_call[15] = 0;
        }
    }
    if (on && gps.on && gps.fix)
        ft_latlon_to_grid4(gps.lat_e6, gps.lon_e6, st.my_grid);
#endif
    uint8_t new_ft4 = (uint8_t)(is_ft4 ? 1 : 0);
    int proto_changed = (st.is_ft4 != new_ft4);
    st.is_ft4 = new_ft4;
    st.active = (uint8_t)(on ? 1 : 0);
    if (!on) {
        ft8_stop();
    } else if (proto_changed || !wf_ready) {
        wf_setup(st.is_ft4);
    }
#ifndef FT8_HOST_TEST
    radio_ft8_usb_enable(st.active);
#endif
}

int ft8_is_active(void)
{
    return st.active;
}

void ft8_set_protocol(int is_ft4)
{
    uint8_t v = (uint8_t)(is_ft4 ? 1 : 0);
    if (st.is_ft4 != v) {
        st.is_ft4 = v;
        ft8_stop();
        wf_setup(v);
        cfg_dirty = 1;
    }
}

void ft8_set_slot_parity(int parity)
{
    st.slot_parity = (uint8_t)(parity ? 1 : 0);
    cfg_dirty = 1;
}

void ft8_set_tx_hz(uint16_t hz)
{
    if (hz < 200) hz = 200;
    if (hz > 2800) hz = 2800;
    st.tx_hz = hz;
    cfg_dirty = 1;
}

void ft8_set_follow_hz(int follow)
{
    st.follow_rx_hz = (uint8_t)(follow ? 1 : 0);
    cfg_dirty = 1;
}

void ft8_set_auto_mode(int mode)
{
    if (mode < FT_AUTO_MANUEL) mode = FT_AUTO_MANUEL;
    if (mode > FT_AUTO_AUTO) mode = FT_AUTO_AUTO;
    st.auto_mode = (uint8_t)mode;
    cfg_dirty = 1;
}

void ft8_set_sort_order(int order)
{
    st.sort_order = (uint8_t)(order & 3);
    cfg_dirty = 1;
}

void ft8_set_max_tries(int tries)
{
    if (tries < 1) tries = 1;
    if (tries > 12) tries = 12;
    st.max_tries = (uint8_t)tries;
    cfg_dirty = 1;
}

void ft8_set_cq_only(int cq_only)
{
    st.cq_only = (uint8_t)(cq_only ? 1 : 0);
}

void ft8_set_clock_gps(int use_gps)
{
    st.use_gps_time = (uint8_t)(use_gps ? 1 : 0);
    cfg_dirty = 1;
}

void ft8_set_manual_utc(int hh, int mm, int ss)
{
    if (hh < 0) hh = 0;
    if (hh > 23) hh = 23;
    if (mm < 0) mm = 0;
    if (mm > 59) mm = 59;
    if (ss < 0) ss = 0;
    if (ss > 59) ss = 59;
    man_utc_base_sec = (uint32_t)hh * 3600u + (uint32_t)mm * 60u + (uint32_t)ss;
    man_utc_base_ms = now_ms();
    man_utc_set = 1;
    st.utc_valid = 1;
}

void ft8_set_station(const char *call, const char *grid)
{
    if (call && call[0]) {
        int i = 0;
        for (; i < 15 && call[i]; i++)
            st.my_call[i] = (char)toupper((unsigned char)call[i]);
        st.my_call[i] = 0;
    }
    if (grid && is_grid4(grid)) {
        int i = 0;
        for (; i < 4 && grid[i]; i++)
            st.my_grid[i] = (char)toupper((unsigned char)grid[i]);
        st.my_grid[4] = 0;
    }
    cfg_dirty = 1;
}

void ft8_select_row(int msg_idx)
{
    /* Map filtered index to rx_rows */
    int seen = 0;
    for (int i = 0; i < rx_row_n; i++) {
        if (st.cq_only && !rx_rows[i].is_cq) continue;
        if (seen == msg_idx) {
            const struct ft8_rx_row *r = &rx_rows[i];
            if (!r->call[0] || strcmp(r->call, st.my_call) == 0) return;
            strncpy(st.target_call, r->call, 15);
            st.target_call[15] = 0;
            const char *g = r->grid[0] ? r->grid : lookup_heard_grid(r->call);
            strncpy(st.target_grid, g, 7);
            st.target_grid[7] = 0;
            st.target_snr = r->snr;
            st.slot_parity = (uint8_t)((r->slot & 1u) ^ 1u);
            if (st.follow_rx_hz) st.tx_hz = r->freq_hz;
            strncpy(st.last_rx_msg, r->text, sizeof(st.last_rx_msg) - 1);
            st.stage = FT_STAGE_GRID;
            st.tries = 0;
            build_tx_message();
            return;
        }
        seen++;
    }
}

void ft8_set_stage(int stage)
{
    if (stage < FT_STAGE_IDLE || stage > FT_STAGE_73) return;
    st.stage = (uint8_t)stage;
    st.tries = 0;
    build_tx_message();
}

void ft8_call_or_stop(int selected_msg_idx)
{
    if (st.tx_armed || st.transmitting) {
        ft8_stop();
        return;
    }
#ifndef FT8_HOST_TEST
    if (gps.on && gps.fix && !st.my_grid[0])
        ft_latlon_to_grid4(gps.lat_e6, gps.lon_e6, st.my_grid);
#endif
    if (selected_msg_idx >= 0) {
        ft8_select_row(selected_msg_idx);
    }
    if (st.stage == FT_STAGE_IDLE || (!st.target_call[0] && st.stage != FT_STAGE_CQ)) {
        st.stage = FT_STAGE_CQ;
        st.target_call[0] = 0;
        st.tries = 0;
        build_tx_message();
    }
    st.tx_armed = 1;
}

void ft8_stop(void)
{
    st.tx_armed = 0;
    st.tries = 0;
    st.stage = FT_STAGE_IDLE;
    st.target_call[0] = 0;
    st.target_grid[0] = 0;
    st.tx_msg[0] = 0;
    if (st.transmitting) {
        tx_stop_flag = 1;
        tx_on_flag = 0;
        st.transmitting = 0;
#ifndef FT8_HOST_TEST
        radio_want_tx = 0;
#endif
    }
}

void ft8_clear_list(void)
{
    rx_row_n = 0;
}

void ft8_ui_tick(void)
{
    uint8_t hh, mm, ss;
    uint16_t ms;
    st.utc_valid = (uint8_t)get_utc_clock(&hh, &mm, &ss, &ms);
    st.utc_hh = hh;
    st.utc_mm = mm;
    st.utc_ss = ss;
    st.utc_ms = ms;
    st.cur_slot = slot_from_utc(hh, mm, ss, ms, st.is_ft4, &st.slot_pct, &st.slot_rem_ds);

    uint32_t age = now_ms() - last_rx_audio_ms;
    st.audio_age_ms = age > 60000u ? 60000u : (uint16_t)age;

#ifndef FT8_HOST_TEST
    if (!st.active || radio.mode != RADIO_USB) return;

    /* Check max_tries expiration */
    if (st.tx_armed && !st.transmitting && st.tries >= st.max_tries) {
        if (st.auto_mode == FT_AUTO_AUTO && st.stage != FT_STAGE_CQ) {
            st.stage = FT_STAGE_CQ;
            st.target_call[0] = 0;
            st.tries = 0;
            build_tx_message();
        } else {
            st.tx_armed = 0;
            st.stage = FT_STAGE_IDLE;
            st.tries = 0;
        }
    }

    /* Key transmitter at start of matching parity slot (within first 15% of slot) */
    if (st.tx_armed && !st.transmitting && !radio_tx.on &&
        ((st.cur_slot & 1u) == st.slot_parity) &&
        st.slot_pct < 150 && st.cur_slot != tx_fired_slot) {
        tx_fired_slot = st.cur_slot;
        if (radio_tx_possible())
            radio_want_tx = st.is_ft4 ? 8 : 15;
    }

    /* After final 73 transmission finishes, disarm or resume CQ in AUTO */
    if (!st.transmitting && !radio_tx.on && st.tx_armed &&
        st.cur_slot == tx_fired_slot && st.slot_pct > 860) {
        if (st.stage == FT_STAGE_73) {
            if (st.auto_mode == FT_AUTO_AUTO) {
                st.stage = FT_STAGE_CQ;
                st.target_call[0] = 0;
                st.tries = 0;
                build_tx_message();
            } else {
                st.tx_armed = 0;
                st.stage = FT_STAGE_IDLE;
            }
        } else if (st.auto_mode == FT_AUTO_MANUEL) {
            st.tx_armed = 0;
        }
    }
#endif
}

/* ---- SD card persistence (\IC-705\FT8.CFG and \IC-705\FTLOG.ADI) ---- */
void ft8_card_poll(void)
{
#ifndef FT8_HOST_TEST
    static uint8_t io_buf[8192];
    if (!ic705_dir) return;

    if (!cfg_loaded) {
        cfg_loaded = 1;
        struct settings s;
        settings_get(&s);
        if (s.my_call[0]) {
            strncpy(st.my_call, s.my_call, 15);
            st.my_call[15] = 0;
        }

        uint32_t cl = 0, sz = 0;
        if (!fat_find_in(ic705_dir, FT_CFG_FILE, 0, &cl, &sz) &&
            sz > 0 && sz < 512 && !fat_load(cl, sz, io_buf, 512)) {
            io_buf[sz] = 0;
            /* Format: CALL|GRID|HZ|AUTO|SORT|TRIES|GPS|FOLLOW */
            char *p = (char *)io_buf;
            char *f[8] = {0};
            int nf = 0;
            f[nf++] = p;
            while (*p && nf < 8) {
                if (*p == '|' || *p == '\n' || *p == '\r') {
                    char c = *p;
                    *p = 0;
                    if (c == '|') f[nf++] = p + 1;
                    else break;
                }
                p++;
            }
            if (nf >= 2) ft8_set_station(f[0], f[1]);
            if (nf >= 3) st.tx_hz = (uint16_t)atoi(f[2]);
            if (nf >= 4) st.auto_mode = (uint8_t)atoi(f[3]);
            if (nf >= 5) st.sort_order = (uint8_t)atoi(f[4]);
            if (nf >= 6) st.max_tries = (uint8_t)atoi(f[5]);
            if (nf >= 7) st.use_gps_time = (uint8_t)atoi(f[6]);
            if (nf >= 8) st.follow_rx_hz = (uint8_t)atoi(f[7]);
            cfg_dirty = 0;
        }

        /* Load existing FTLOG.ADI to populate qso_logs & worked_calls */
        cl = 0; sz = 0;
        if (!fat_find_in(ic705_dir, FT_LOG_FILE, 0, &cl, &sz) &&
            sz > 0 && !fat_load(cl, sz < sizeof(io_buf) - 1 ? sz : sizeof(io_buf) - 1, io_buf, sizeof(io_buf))) {
            uint32_t n = sz < sizeof(io_buf) - 1 ? sz : sizeof(io_buf) - 1;
            io_buf[n] = 0;
            char *p = (char *)io_buf;
            while (*p) {
                /* Find <call:N>XXXX */
                if (strncmp(p, "<call:", 6) == 0) {
                    const char *gt = strchr(p, '>');
                    if (gt) {
                        struct ft8_log_entry le;
                        memset(&le, 0, sizeof(le));
                        int k = 0;
                        gt++;
                        while (gt[k] && gt[k] != ' ' && gt[k] != '<' && k < 15) {
                            le.call[k] = gt[k];
                            k++;
                        }
                        le.call[k] = 0;
                        mark_worked(le.call);
                        /* Parse optional fields on same line */
                        const char *eol = strchr(gt, '\n');
                        if (!eol) eol = gt + strlen(gt);
                        for (const char *q = gt; q < eol; q++) {
                            if (strncmp(q, "<gridsquare:", 12) == 0) {
                                const char *g = strchr(q, '>');
                                if (g && g < eol) {
                                    g++;
                                    int m = 0;
                                    while (g + m < eol && g[m] != ' ' && g[m] != '<' && m < 7) { le.grid[m] = g[m]; m++; }
                                }
                            } else if (strncmp(q, "<mode:", 6) == 0) {
                                const char *g = strchr(q, '>');
                                if (g && g < eol) {
                                    g++;
                                    int m = 0;
                                    while (g + m < eol && g[m] != ' ' && g[m] != '<' && m < 5) { le.mode[m] = g[m]; m++; }
                                }
                            } else if (strncmp(q, "<qso_date:", 10) == 0) {
                                const char *g = strchr(q, '>');
                                if (g && g < eol) {
                                    g++;
                                    int m = 0;
                                    while (g + m < eol && g[m] != ' ' && g[m] != '<' && m < 8) { le.date[m] = g[m]; m++; }
                                }
                            } else if (strncmp(q, "<time_on:", 9) == 0) {
                                const char *g = strchr(q, '>');
                                if (g && g < eol) {
                                    g++;
                                    int m = 0;
                                    while (g + m < eol && g[m] != ' ' && g[m] != '<' && m < 6) { le.time[m] = g[m]; m++; }
                                }
                            } else if (strncmp(q, "<rst_sent:", 10) == 0) {
                                const char *g = strchr(q, '>');
                                if (g && g < eol) le.rst_sent = (int16_t)atoi(g + 1);
                            } else if (strncmp(q, "<rst_rcvd:", 10) == 0) {
                                const char *g = strchr(q, '>');
                                if (g && g < eol) le.rst_rcvd = (int16_t)atoi(g + 1);
                            }
                        }
                        if (qso_log_n < FT8_MAX_LOG) {
                            for (int j = qso_log_n; j > 0; j--) qso_logs[j] = qso_logs[j - 1];
                            qso_logs[0] = le;
                            qso_log_n++;
                        }
                        p = (char *)eol;
                        continue;
                    }
                }
                p++;
            }
        }
    }

    if (cfg_dirty) {
        cfg_dirty = 0;
        char cbuf[128];
        int n = format(cbuf, sizeof(cbuf), "%s|%s|%u|%u|%u|%u|%u|%u\n",
                       st.my_call, st.my_grid, st.tx_hz, st.auto_mode,
                       st.sort_order, st.max_tries, st.use_gps_time, st.follow_rx_hz);
        if (n > 0)
            fat_write(ic705_dir, FT_CFG_FILE, (const uint8_t *)cbuf, (uint32_t)n, FT_FILE_DATE, 0);
    }

    if (log_dirty && pending_adif_len > 0) {
        log_dirty = 0;
        uint32_t cl = 0, sz = 0;
        int off = 0;
        if (!fat_find_in(ic705_dir, FT_LOG_FILE, 0, &cl, &sz) && sz > 0) {
            if (sz < sizeof(io_buf) - 300 && !fat_load(cl, sz, io_buf, sizeof(io_buf))) {
                off = (int)sz;
            }
        } else {
            off = format((char *)io_buf, sizeof(io_buf),
                         "Open705 FT8/FT4 ADIF Log\n<adif_ver:5>3.1.6 <programid:7>Open705 <eoh>\n");
        }
        if (off + pending_adif_len < (int)sizeof(io_buf)) {
            memcpy(io_buf + off, pending_adif, (unsigned)pending_adif_len);
            off += pending_adif_len;
            pending_adif_len = 0;
            fat_write(ic705_dir, FT_LOG_FILE, io_buf, (uint32_t)off, FT_FILE_DATE, 0);
        }
    }
#endif
}

void ft8_get_state(struct ft8_state_snap *out)
{
    if (out) *out = st;
}

int ft8_get_rows(struct ft8_rx_row *out, int max_n, int cq_only)
{
    int n = 0;
    for (int i = 0; i < rx_row_n && n < max_n; i++) {
        if (cq_only && !rx_rows[i].is_cq) continue;
        out[n++] = rx_rows[i];
    }
    return n;
}

int ft8_get_logs(struct ft8_log_entry *out, int max_n)
{
    int n = qso_log_n < max_n ? qso_log_n : max_n;
    for (int i = 0; i < n; i++)
        out[i] = qso_logs[i];
    return n;
}
