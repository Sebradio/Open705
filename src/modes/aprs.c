/* APRS 1200 baud (Bell 202 AFSK + AX.25) RX/TX modem (aprs.h, modes.h dv_aprs).
 *
 * RX: Non-coherent quadrature correlator at LINK_RATE = 24 kHz (20 exact
 *     samples per bit) for Mark (1200 Hz) and Space (2200 Hz) -> DPLL clock
 *     recovery -> NRZI -> HDLC bit-unstuffing -> CRC-16-CCITT (AX.25 FCS) ->
 *     APRS uncompressed, compressed Base-91, and Mic-E position decoders.
 *
 * TX: Encodes AX.25 UI APRS beacon using live internal GNSS (drivers/gps.h)
 *     or manual/status fallback -> HDLC flags + bit-stuffing + CRC-16 ->
 *     phase-continuous Bell 202 AFSK (+/- 3.0 kHz FM deviation) at 24 kHz. */
#include <stddef.h>
#include "lib.h"
#include "board.h"
#include "dsp_math.h"
#include "gps.h"
#include "radio.h"
#include "settings.h"
#include "modes.h"
#include "aprs.h"

#define PI_F        3.14159265f
#define TWO_PI_F    6.28318530f
#define AFSK_SPB    20                  /* 24000 Hz / 1200 baud = 20 exact samples */
#define AFSK_MARK   1200.0f
#define AFSK_SPACE  2200.0f
#define AFSK_DEV    24576.0f            /* +/- 3.0 kHz FM deviation (LINK_DEV_FULL = 4000 Hz) */
#define AX25_MAX    330
#define TX_PRE_FLAGS  45                /* 300 ms TXDELAY at 1200 bps */
#define TX_POST_FLAGS  6                /* 40 ms TXTAIL */

struct aprs_stats aprs_stats;

char    aprs_beacon_comment[48] = "Open705 by Sebradio";
char    aprs_sym_table = '/';
char    aprs_sym_code  = '[';           /* human/portable */
int32_t aprs_manual_lat_e6;
int32_t aprs_manual_lon_e6;
int     aprs_auto_min;
volatile int aprs_audio_mon;            /* 0 = silent (default), 1 = monitor AFSK audio */

/* ---- thread-safe station table and packet ring ---- */
static struct aprs_station stations[APRS_MAX_STATIONS];
static int n_stations;
static struct aprs_pkt pkt_ring[APRS_LOG_MAX];
static volatile uint32_t pkt_wr;
static volatile uint32_t seq_num;

int aprs_station_count(void) { return n_stations; }
uint32_t aprs_seq(void) { return seq_num; }

int aprs_station_get(int idx, struct aprs_station *out)
{
    if (!out || idx < 0 || idx >= n_stations)
        return 0;
    *out = stations[idx];
    return 1;
}

int aprs_pkt_count(void)
{
    uint32_t w = pkt_wr;
    return w > APRS_LOG_MAX ? APRS_LOG_MAX : (int)w;
}

int aprs_pkt_get(int newest_idx, struct aprs_pkt *out)
{
    uint32_t w = pkt_wr;
    int cnt = w > APRS_LOG_MAX ? APRS_LOG_MAX : (int)w;

    if (!out || newest_idx < 0 || newest_idx >= cnt)
        return 0;
    uint32_t idx = (w - 1u - (uint32_t)newest_idx) % APRS_LOG_MAX;
    *out = pkt_ring[idx];
    return 1;
}

void aprs_clear(void)
{
    n_stations = 0;
    pkt_wr = 0;
    seq_num++;
}

/* ---- helper math ---- */
static float wrap_pi(float x)
{
    while (x > PI_F) x -= TWO_PI_F;
    while (x < -PI_F) x += TWO_PI_F;
    return x;
}

/* ---- CRC-16-CCITT (X.25 / AX.25 FCS) ---- */
static uint16_t ax25_crc(const uint8_t *buf, int len)
{
    uint16_t crc = 0xFFFFu;

    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
    }
    return (uint16_t)(crc ^ 0xFFFFu);
}

/* ---- AX.25 address helpers ---- */
static void decode_call(const uint8_t a[7], char out[12])
{
    int n = 0;
    for (int i = 0; i < 6; i++) {
        char c = (char)((a[i] >> 1) & 0x7Fu);
        if (c != ' ' && c >= 0x20 && c <= 0x7E)
            out[n++] = c;
    }
    int ssid = (a[6] >> 1) & 0x0Fu;
    if (ssid > 0) {
        out[n++] = '-';
        if (ssid >= 10)
            out[n++] = (char)('0' + ssid / 10);
        out[n++] = (char)('0' + ssid % 10);
    }
    out[n] = 0;
}

static void encode_call(const char *call, int default_ssid, int last, int h_bit, uint8_t out[7])
{
    int i = 0, ssid = default_ssid;

    for (int k = 0; k < 6; k++)
        out[k] = (uint8_t)(' ' << 1);
    while (call[i] && call[i] != '-' && i < 6) {
        char c = call[i];
        if (c >= 'a' && c <= 'z')
            c -= 32;
        out[i] = (uint8_t)((c & 0x7Fu) << 1);
        i++;
    }
    while (call[i] && call[i] != '-')
        i++;
    if (call[i] == '-') {
        int v = 0;
        i++;
        while (call[i] >= '0' && call[i] <= '9') {
            v = v * 10 + (call[i] - '0');
            i++;
        }
        if (v >= 0 && v <= 15)
            ssid = v;
    }
    out[6] = (uint8_t)((h_bit ? 0x80u : 0x00u) | 0x60u | ((ssid & 0x0Fu) << 1) | (last ? 1u : 0u));
}

/* ---- APRS Position Parsers ---- */
static int is_dig(char c) { return c >= '0' && c <= '9'; }

static int parse_uncompressed_pos(const char *p, int len,
                                  int32_t *lat_e6, int32_t *lon_e6,
                                  char *sym_t, char *sym_c, const char **cmt)
{
    /* DDMM.hhN T DDDMM.hhE C  (19 chars min) */
    if (len < 19)
        return 0;
    if (!is_dig(p[0]) || !is_dig(p[1]) || !is_dig(p[2]) || !is_dig(p[3]) || p[4] != '.')
        return 0;
    char ns = p[7];
    if (ns != 'N' && ns != 'S' && ns != 'n' && ns != 's')
        return 0;
    if (!is_dig(p[9]) || !is_dig(p[10]) || !is_dig(p[11]) || !is_dig(p[12]) || !is_dig(p[13]) || p[14] != '.')
        return 0;
    char ew = p[17];
    if (ew != 'E' && ew != 'W' && ew != 'e' && ew != 'w')
        return 0;

    int lat_d = (p[0] - '0') * 10 + (p[1] - '0');
    int lat_m = (p[2] - '0') * 10 + (p[3] - '0');
    int lat_h = (is_dig(p[5]) ? (p[5] - '0') : 0) * 10 + (is_dig(p[6]) ? (p[6] - '0') : 0);
    int lon_d = (p[9] - '0') * 100 + (p[10] - '0') * 10 + (p[11] - '0');
    int lon_m = (p[12] - '0') * 10 + (p[13] - '0');
    int lon_h = (is_dig(p[15]) ? (p[15] - '0') : 0) * 10 + (is_dig(p[16]) ? (p[16] - '0') : 0);

    if (lat_d > 90 || lat_m >= 60 || lon_d > 180 || lon_m >= 60)
        return 0;
    int32_t la = lat_d * 1000000 + (lat_m * 100 + lat_h) * 10000 / 60;
    int32_t lo = lon_d * 1000000 + (lon_m * 100 + lon_h) * 10000 / 60;
    if (ns == 'S' || ns == 's') la = -la;
    if (ew == 'W' || ew == 'w') lo = -lo;
    *lat_e6 = la;
    *lon_e6 = lo;
    *sym_t = p[8];
    *sym_c = p[18];
    *cmt = p + 19;
    return 1;
}

static int parse_compressed_pos(const char *p, int len,
                                int32_t *lat_e6, int32_t *lon_e6,
                                char *sym_t, char *sym_c, const char **cmt)
{
    /* T YYYY XXXX C cs T  (13 chars min) */
    if (len < 13)
        return 0;
    if (p[0] != '/' && p[0] != '\\' && !(p[0] >= 'A' && p[0] <= 'Z') && !is_dig(p[0]))
        return 0;
    for (int i = 1; i <= 8; i++)
        if ((unsigned char)p[i] < 33 || (unsigned char)p[i] > 123)
            return 0;
    int32_t y = ((p[1] - 33) * 91 + (p[2] - 33)) * 91 * 91 + (p[3] - 33) * 91 + (p[4] - 33);
    int32_t x = ((p[5] - 33) * 91 + (p[6] - 33)) * 91 * 91 + (p[7] - 33) * 91 + (p[8] - 33);
    float la = 90.0f - (float)y / 380926.0f;
    float lo = -180.0f + (float)x / 190463.0f;
    if (la < -90.0f || la > 90.0f || lo < -180.0f || lo > 180.0f)
        return 0;
    *lat_e6 = (int32_t)(la * 1e6f);
    *lon_e6 = (int32_t)(lo * 1e6f);
    *sym_t = p[0];
    *sym_c = p[9];
    *cmt = p + 13;
    return 1;
}

static int mice_digit(char c, int *flag)
{
    if (c >= '0' && c <= '9') { *flag = 0; return c - '0'; }
    if (c >= 'A' && c <= 'J') { *flag = 0; return c - 'A'; }
    if (c >= 'P' && c <= 'Y') { *flag = 1; return c - 'P'; }
    if (c == 'K' || c == 'L') { *flag = 0; return 0; }
    if (c == 'Z')             { *flag = 1; return 0; }
    return -1;
}

static int parse_mice_pos(const uint8_t dst7[7], const char *info, int len,
                          int32_t *lat_e6, int32_t *lon_e6,
                          char *sym_t, char *sym_c, const char **cmt)
{
    if (len < 9)
        return 0;
    int d[6], fl[6];
    for (int i = 0; i < 6; i++) {
        char c = (char)((dst7[i] >> 1) & 0x7Fu);
        d[i] = mice_digit(c, &fl[i]);
        if (d[i] < 0)
            return 0;
    }
    int lat_d = d[0] * 10 + d[1];
    int lat_m = d[2] * 10 + d[3];
    int lat_h = d[4] * 10 + d[5];
    int is_north = fl[3];
    int lon_off100 = fl[4];
    int is_west = fl[5];

    int lon_d = (unsigned char)info[1] - 28;
    if (lon_off100) lon_d += 100;
    if (lon_d >= 180 && lon_d <= 189) lon_d -= 80;
    else if (lon_d >= 190 && lon_d <= 199) lon_d -= 190;
    int lon_m = (unsigned char)info[2] - 28;
    if (lon_m >= 60) lon_m -= 60;
    int lon_h = (unsigned char)info[3] - 28;
    if (lat_d > 90 || lat_m >= 60 || lon_d < 0 || lon_d > 180 || lon_m < 0 || lon_m >= 60 || lon_h < 0 || lon_h >= 100)
        return 0;

    int32_t la = lat_d * 1000000 + (lat_m * 100 + lat_h) * 10000 / 60;
    int32_t lo = lon_d * 1000000 + (lon_m * 100 + lon_h) * 10000 / 60;
    if (!is_north) la = -la;
    if (is_west)   lo = -lo;
    *lat_e6 = la;
    *lon_e6 = lo;
    *sym_c = info[7];
    *sym_t = info[8];
    *cmt = info + 9;
    return 1;
}

static int str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void upsert_station(const char *call, int has_pos, int32_t lat_e6, int32_t lon_e6,
                           char sym_t, char sym_c, const char *comment, int cmt_len)
{
    int idx = -1;

    for (int i = 0; i < n_stations; i++) {
        if (str_eq(stations[i].call, call)) {
            idx = i;
            break;
        }
    }
    struct aprs_station st;
    if (idx >= 0) {
        st = stations[idx];
        /* Move to slot 0 (newest first) */
        if (idx > 0)
            memmove(&stations[1], &stations[0], (size_t)idx * sizeof(stations[0]));
    } else {
        memset(&st, 0, sizeof st);
        int k = 0;
        while (call[k] && k < (int)sizeof(st.call) - 1) {
            st.call[k] = call[k];
            k++;
        }
        st.call[k] = 0;
        int move_n = n_stations < APRS_MAX_STATIONS ? n_stations : APRS_MAX_STATIONS - 1;
        if (move_n > 0)
            memmove(&stations[1], &stations[0], (size_t)move_n * sizeof(stations[0]));
        if (n_stations < APRS_MAX_STATIONS)
            n_stations++;
    }
    if (has_pos) {
        st.has_pos = 1;
        st.lat_e6 = lat_e6;
        st.lon_e6 = lon_e6;
        st.sym_table = sym_t;
        st.sym_code = sym_c;
    }
    if (comment && cmt_len > 0) {
        int out = 0;
        for (int i = 0; i < cmt_len && out < APRS_COMMENT_MAX - 1; i++) {
            unsigned char c = (unsigned char)comment[i];
            if (c >= 0x20 && c <= 0x7E)
                st.comment[out++] = (char)c;
        }
        while (out > 0 && st.comment[out - 1] == ' ')
            out--;
        st.comment[out] = 0;
    }
    st.tick_ms = ticks() / TICKS_PER_MS;
    st.rx_count++;
    stations[0] = st;
    seq_num++;
}

static void handle_ax25_frame(const uint8_t *buf, int len)
{
    if (len < 18)
        return;
    uint16_t rx_fcs = (uint16_t)(buf[len - 2] | ((uint16_t)buf[len - 1] << 8));
    if (ax25_crc(buf, len - 2) != rx_fcs) {
        aprs_stats.rx_crc_bad++;
        return;
    }
    aprs_stats.rx_frames++;

    /* Walk address fields (7 bytes each until bit 0 of byte 6 is set) */
    int pos = 14;
    if (!(buf[13] & 1u)) {
        while (pos + 7 <= len - 2) {
            int last = buf[pos + 6] & 1u;
            pos += 7;
            if (last)
                break;
        }
    }
    if (pos + 2 > len - 2)
        return;
    uint8_t ctrl = buf[pos++];
    uint8_t pid  = buf[pos++];
    if ((ctrl & 0xEFu) != 0x03u || pid != 0xF0u)
        return;

    const char *info = (const char *)(buf + pos);
    int ilen = (len - 2) - pos;
    if (ilen <= 0)
        return;

    char dst[12], src[12];
    decode_call(buf, dst);
    decode_call(buf + 7, src);

    /* Store raw packet in ring */
    uint32_t pi = pkt_wr % APRS_LOG_MAX;
    memcpy(pkt_ring[pi].src, src, sizeof(src));
    memcpy(pkt_ring[pi].dst, dst, sizeof(dst));
    int copy_n = ilen < (int)sizeof(pkt_ring[pi].info) - 1 ? ilen : (int)sizeof(pkt_ring[pi].info) - 1;
    int out = 0;
    for (int i = 0; i < copy_n; i++) {
        unsigned char c = (unsigned char)info[i];
        if (c >= 0x20 && c <= 0x7E)
            pkt_ring[pi].info[out++] = (char)c;
    }
    pkt_ring[pi].info[out] = 0;
    pkt_ring[pi].tick_ms = ticks() / TICKS_PER_MS;
    pkt_wr++;

    /* Decode APRS position */
    int32_t lat_e6 = 0, lon_e6 = 0;
    char sym_t = '/', sym_c = '-';
    const char *cmt = info + 1;
    int has_pos = 0;
    char dti = info[0];

    if (dti == '!' || dti == '=' || dti == '/' || dti == '@') {
        int off = (dti == '/' || dti == '@') ? 8 : 1;
        if (ilen > off) {
            has_pos = parse_uncompressed_pos(info + off, ilen - off, &lat_e6, &lon_e6, &sym_t, &sym_c, &cmt);
            if (!has_pos)
                has_pos = parse_compressed_pos(info + off, ilen - off, &lat_e6, &lon_e6, &sym_t, &sym_c, &cmt);
        }
    } else if (dti == '`' || dti == '\'') {
        has_pos = parse_mice_pos(buf, info, ilen, &lat_e6, &lon_e6, &sym_t, &sym_c, &cmt);
    }

    if (has_pos)
        aprs_stats.rx_pos++;
    int cmt_len = (int)((info + ilen) - cmt);
    if (cmt_len < 0) cmt_len = 0;
    upsert_station(src, has_pos, lat_e6, lon_e6, sym_t, sym_c, cmt, cmt_len);
}

/* ---- Bell 202 AFSK RX Demodulator ---- */
static float cm[AFSK_SPB], sm[AFSK_SPB], cs[AFSK_SPB], ss[AFSK_SPB];
static int tables_ready;

static void init_tables(void)
{
    if (tables_ready)
        return;
    for (int k = 0; k < AFSK_SPB; k++) {
        float am = wrap_pi(TWO_PI_F * AFSK_MARK * (float)k / (float)LINK_RATE);
        float as = wrap_pi(TWO_PI_F * AFSK_SPACE * (float)k / (float)LINK_RATE);
        cm[k] = cos_(am);
        sm[k] = sin_(am);
        cs[k] = cos_(as);
        ss[k] = sin_(as);
    }
    tables_ready = 1;
}

static struct {
    float buf[AFSK_SPB];
    int   pos;
    float dc;
    float bp_x1, bp_x2, bp_y1, bp_y2;   /* 1700 Hz Q=1.1 audio bandpass @ 24 kHz */
    float em_avg, es_avg;               /* adaptive Mark/Space twist compensation */
    float phase;
    int   prev_tone;
    int   nrzi_prev;
    /* HDLC deframer */
    int     in_frame;
    int     ones;
    uint8_t cur_byte;
    int     bit_pos;
    uint8_t frame[AX25_MAX];
    int     flen;
} rx;

static void rx_hdlc_bit(int bit)
{
    if (bit) {
        rx.ones++;
        if (rx.ones >= 7) {
            rx.in_frame = 0;
            rx.flen = 0;
            rx.bit_pos = 0;
            return;
        }
        if (rx.in_frame) {
            rx.cur_byte |= (uint8_t)(1u << rx.bit_pos);
            if (++rx.bit_pos == 8) {
                if (rx.flen < AX25_MAX)
                    rx.frame[rx.flen++] = rx.cur_byte;
                rx.cur_byte = 0;
                rx.bit_pos = 0;
            }
        }
    } else {
        if (rx.ones == 6) {
            /* HDLC flag 0x7E */
            if (rx.in_frame && rx.flen >= 18 && rx.bit_pos == 7)
                handle_ax25_frame(rx.frame, rx.flen);
            rx.in_frame = 1;
            rx.flen = 0;
            rx.cur_byte = 0;
            rx.bit_pos = 0;
        } else if (rx.ones == 5) {
            /* Bit-stuffed 0: drop it */
        } else if (rx.in_frame) {
            /* Normal 0 bit */
            if (++rx.bit_pos == 8) {
                if (rx.flen < AX25_MAX)
                    rx.frame[rx.flen++] = rx.cur_byte;
                rx.cur_byte = 0;
                rx.bit_pos = 0;
            }
        }
        rx.ones = 0;
    }
}

static void aprs_rx_start(void)
{
    init_tables();
    memset(&rx, 0, sizeof rx);
}

static void aprs_rx_samples(const int16_t *x, int n)
{
    static int16_t mon_buf[96];
    static int mon_cnt, dec_acc, dec_n;
    int mon = aprs_audio_mon && dv_pcm;
    if (mon && radio.sql >= 127) {
        int t = (radio.sql - 127) * 16383 >> 7;
        if (radio.smeter < 0 || radio_smeter_scaled(radio.smeter) <= t)
            mon = 0;
    }

    for (int i = 0; i < n; i++) {
        float s = (float)x[i];
        rx.dc += 0.01f * (s - rx.dc);
        float hp = s - rx.dc;
        /* RBJ biquad bandpass f0=1700 Hz Q=1.1 @ 24 kHz (passes Bell 202 1200/2200 Hz cleanly) */
        float bp = 0.1636607f * (hp - rx.bp_x2) + 1.5097352f * rx.bp_y1 - 0.6726787f * rx.bp_y2;
        rx.bp_x2 = rx.bp_x1;
        rx.bp_x1 = hp;
        rx.bp_y2 = rx.bp_y1;
        rx.bp_y1 = bp;
        rx.buf[rx.pos] = bp;
        rx.pos = (rx.pos + 1) % AFSK_SPB;

        if (mon) {
            dec_acc += (int)hp;
            if (++dec_n >= 3) {         /* 24 kHz -> 8 kHz audio */
                int v = dec_acc / 5;    /* comfortable listening level */
                if (v > 28000) v = 28000;
                if (v < -28000) v = -28000;
                mon_buf[mon_cnt++] = (int16_t)v;
                dec_acc = 0;
                dec_n = 0;
                if (mon_cnt >= 80) {
                    dv_pcm(mon_buf, mon_cnt);
                    mon_cnt = 0;
                }
            }
        }

        float im = 0.0f, qm = 0.0f, is = 0.0f, qs = 0.0f;
        int p = rx.pos;
        for (int k = 0; k < AFSK_SPB; k++) {
            float v = rx.buf[p];
            if (++p >= AFSK_SPB) p = 0;
            im += v * cm[k];
            qm += v * sm[k];
            is += v * cs[k];
            qs += v * ss[k];
        }
        float pm = im * im + qm * qm;
        float ps = is * is + qs * qs;
        /* Slow adaptive twist equalization (handles FM pre-emphasis/de-emphasis imbalance) */
        rx.em_avg += (pm > rx.em_avg ? 0.01f : 0.0005f) * (pm - rx.em_avg);
        rx.es_avg += (ps > rx.es_avg ? 0.01f : 0.0005f) * (ps - rx.es_avg);
        float ratio = (rx.em_avg > 1e3f && rx.es_avg > 1e3f) ? (rx.em_avg / rx.es_avg) : 1.0f;
        if (ratio > 4.0f)  ratio = 4.0f;
        if (ratio < 0.25f) ratio = 0.25f;
        int tone = pm >= ps * ratio ? 1 : 0;

        if (tone != rx.prev_tone) {
            rx.prev_tone = tone;
            rx.phase += 0.25f * (0.5f * (float)AFSK_SPB - rx.phase);
        }
        rx.phase += 1.0f;
        if (rx.phase >= (float)AFSK_SPB) {
            rx.phase -= (float)AFSK_SPB;
            int bit = (tone == rx.nrzi_prev) ? 1 : 0;
            rx.nrzi_prev = tone;
            rx_hdlc_bit(bit);
        }
    }
}

/* ---- Bell 202 AFSK TX Modulator ---- */
static struct {
    uint8_t bits[3200];                 /* NRZI-ready raw bit stream (max ~350 bytes) */
    int     n_bits;
    int     bit_idx;
    int     sub;                        /* 0..AFSK_SPB-1 within current bit */
    int     tone;                       /* 1 = mark 1200 Hz, 0 = space 2200 Hz */
    float   osc_ph;                     /* continuous phase in [-pi, pi] */
    int     done;
} tx;

static void tx_push_raw_byte(uint8_t b)
{
    for (int i = 0; i < 8 && tx.n_bits < (int)sizeof(tx.bits); i++)
        tx.bits[tx.n_bits++] = (uint8_t)((b >> i) & 1u);
}

static void tx_build_packet(const char *call_in, int has_pos, int32_t lat_e6, int32_t lon_e6)
{
    uint8_t frame[256];
    int n = 0;
    const char *mycall = (call_in && call_in[0]) ? call_in : "N0CALL";

    /* AX.25 Header: Dest APZ705, Src MYCALL-7, Path WIDE1-1, WIDE2-1 */
    encode_call("APZ705", 0, 0, 1, frame + n); n += 7;
    encode_call(mycall, 7, 0, 0, frame + n);   n += 7;
    encode_call("WIDE1", 1, 0, 0, frame + n);  n += 7;
    encode_call("WIDE2", 1, 1, 0, frame + n);  n += 7;
    frame[n++] = 0x03;                  /* UI frame */
    frame[n++] = 0xF0;                  /* No layer 3 */

    char info[120];
    if (has_pos) {
        char ns = lat_e6 >= 0 ? 'N' : 'S';
        char ew = lon_e6 >= 0 ? 'E' : 'W';
        int32_t ala = lat_e6 >= 0 ? lat_e6 : -lat_e6;
        int32_t alo = lon_e6 >= 0 ? lon_e6 : -lon_e6;
        int lad = ala / 1000000;
        int lam_c = (int)(((int64_t)(ala % 1000000) * 6000 + 500000) / 1000000);
        int lod = alo / 1000000;
        int lom_c = (int)(((int64_t)(alo % 1000000) * 6000 + 500000) / 1000000);
        if (lam_c >= 6000) { lam_c = 0; lad++; }
        if (lom_c >= 6000) { lom_c = 0; lod++; }
        format(info, sizeof info, "=%02d%02d.%02d%c%c%03d%02d.%02d%c%c%s",
               lad, lam_c / 100, lam_c % 100, ns, aprs_sym_table,
               lod, lom_c / 100, lom_c % 100, ew, aprs_sym_code, aprs_beacon_comment);
    } else {
        format(info, sizeof info, ">%s", aprs_beacon_comment);
    }
    for (int i = 0; info[i] && n < (int)sizeof(frame) - 2; i++)
        frame[n++] = (uint8_t)info[i];

    uint16_t fcs = ax25_crc(frame, n);
    frame[n++] = (uint8_t)(fcs & 0xFFu);
    frame[n++] = (uint8_t)((fcs >> 8) & 0xFFu);

    /* Pack HDLC bit stream with preamble flags, bit stuffing, and postamble flags */
    tx.n_bits = 0;
    for (int i = 0; i < TX_PRE_FLAGS; i++)
        tx_push_raw_byte(0x7Eu);
    int ones = 0;
    for (int i = 0; i < n; i++) {
        uint8_t b = frame[i];
        for (int k = 0; k < 8 && tx.n_bits < (int)sizeof(tx.bits) - 2; k++) {
            uint8_t bit = (b >> k) & 1u;
            tx.bits[tx.n_bits++] = bit;
            if (bit) {
                if (++ones == 5) {
                    tx.bits[tx.n_bits++] = 0;   /* HDLC bit stuffing */
                    ones = 0;
                }
            } else {
                ones = 0;
            }
        }
    }
    for (int i = 0; i < TX_POST_FLAGS; i++)
        tx_push_raw_byte(0x7Eu);

    tx.bit_idx = 0;
    tx.sub = 0;
    tx.tone = 1;
    tx.osc_ph = 0.0f;
    tx.done = 0;
}

static void aprs_tx_start(void)
{
    struct settings s;
    int has_pos = 0;
    int32_t la = 0, lo = 0;

    init_tables();
    settings_get(&s);
    if (gps.fix) {
        has_pos = 1;
        la = gps.lat_e6;
        lo = gps.lon_e6;
    } else if (aprs_manual_lat_e6 || aprs_manual_lon_e6) {
        has_pos = 1;
        la = aprs_manual_lat_e6;
        lo = aprs_manual_lon_e6;
    }
    tx_build_packet(s.my_call, has_pos, la, lo);
    aprs_stats.tx_beacons++;
}

static int aprs_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    (void)mic;
    if (tx.done) {
        for (int i = 0; i < LINK_TX_PER; i++)
            out[i] = 0;
        return 0;
    }
    for (int i = 0; i < LINK_TX_PER; i++) {
        if (tx.sub == 0) {
            if (tx.bit_idx >= tx.n_bits) {
                tx.done = 1;
                for (; i < LINK_TX_PER; i++)
                    out[i] = 0;
                return 0;
            }
            if (tx.bits[tx.bit_idx++] == 0)
                tx.tone = !tx.tone;     /* NRZI: 0 flips tone, 1 holds tone */
        }
        float freq = tx.tone ? AFSK_MARK : AFSK_SPACE;
        tx.osc_ph = wrap_pi(tx.osc_ph + TWO_PI_F * freq / (float)LINK_RATE);
        out[i] = (int16_t)(sin_(tx.osc_ph) * AFSK_DEV);
        if (++tx.sub >= AFSK_SPB)
            tx.sub = 0;
    }
    return tx.done ? 0 : 1;
}

static void aprs_tx_stop(void)
{
    /* Let the current beacon finish naturally so the packet is never truncated */
}

/* Built-in TX -> RX Bell 202 AFSK loopback self-test (verifies CRC-16, HDLC, NRZI & GPS decode) */
int aprs_self_test(void)
{
    uint32_t before = aprs_stats.rx_pos;
    int16_t buf[LINK_TX_PER];

    aprs_rx_start();
    tx_build_packet("F4TEST-7", 1, 47471234, -552345);
    while (aprs_tx_sample(0, buf))
        aprs_rx_samples(buf, LINK_TX_PER);
    /* Flush trailing samples through correlator */
    memset(buf, 0, sizeof buf);
    for (int i = 0; i < 32; i++)
        aprs_rx_samples(buf, LINK_TX_PER);
    return aprs_stats.rx_pos > before ? 1 : 0;
}

const struct dv_mode dv_aprs = {
    "APRS", aprs_rx_start, aprs_rx_samples, aprs_tx_start, aprs_tx_sample, aprs_tx_stop
};
