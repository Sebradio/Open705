/* Wi-Fi Digital Voice Gateway Monitor (dvgw.h).
 *
 * Pure integer C (no VFP/NEON in wifi_task). All sockets are non-blocking UDP
 * on TI SimpleLink, polled alongside netcon_poll() in wifi_task.
 * Voice frames go to voc_task (voc_cmd.h) and call metadata to call_rx_post(). */
#define LOG_TAG "dvgw"
#include "FreeRTOS.h"
#include "task.h"
#include "call_rx.h"
#include "dvgw.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "nwp.h"
#include "radio.h"
#include "remote.h"
#include "settings.h"
#include "../app/voc_cmd.h"
#include "../modes/dmr_l2.h"
#include <ti/drivers/net/wifi/simplelink.h>

#define CI_ALIVE 1
#define CI_END   2
#define CI_IDS   3
#define CI_TEXT  4

#define KEEPALIVE_MS  5000u
#define CALL_IDLE_MS  1200u
#define RETRY_MS      4000u
#define ALIVE_POST_MS 450u

/* Default French / international starter presets (used if \IC-705\DVGW.TXT absent) */
static const struct dvgw_entry defaults[] = {
    { DVGW_YSF, "YSF France",        "ysf-france.fr",                    42000, ' ', 0,   "" },
    { DVGW_DCS, "DCS033 C (FR)",     "dcs033.xreflector.net",            30051, 'C', 0,   "" },
    { DVGW_M17, "M17-M17 C World",   "204.48.20.149",                    17000, 'C', 0,   "" },
    { DVGW_DMR, "BM France 208",     "2081.master.brandmeister.network", 62031, ' ', 208, "passw0rd" },
    { DVGW_DMR, "BM RI49 20899",     "2081.master.brandmeister.network", 62031, ' ', 20899, "passw0rd" },
    { DVGW_DMR, "FreeDMR France",    "fr.freedmr.uk",                    62031, ' ', 208, "PASSWORD" },
};
#define N_DEFAULTS ((int)(sizeof defaults / sizeof defaults[0]))

static struct dvgw_entry entries[DVGW_MAX];
static int n_entries;
static int loaded;

/* Control flags (GUI / console -> wifi_task) */
static volatile int req_idx = -1;       /* >= 0: connect to this preset */
static volatile int req_connect;        /* 1: connect/reconnect to req_idx */
static volatile int req_stop;           /* 1: disconnect */
static volatile uint32_t req_tg;        /* > 0: live DMR TG retune request */
static volatile int req_tg_flag;
static volatile char req_mod;           /* 'A'..'Z': live M17/DCS module retune */
static volatile int req_mod_flag;

/* SD flags (GUI / console -> remote_task) */
static volatile int file_reload_req;
static volatile int file_save_req;

/* Last Heard ring (newest at index 0, guarded by critical section) */
static struct dvgw_lh lh[DVGW_LH_MAX];
static int lh_n;

/* Snapshot shared with GUI / console (under critical section) */
static struct dvgw_status st = { .active_idx = -1 };

/* wifi_task private state */
static int sock = -1;
static struct dvgw_entry cur;
static int cur_idx = -1;
static uint32_t srv_ip;                 /* host byte order */
static SlSockAddrIn_t srv_addr;
static uint32_t ka_at;
static uint32_t retry_at;
static uint32_t call_last_ms;
static uint32_t alive_post_ms;
static int call_active;
static int call_mode;
static int saved_mode = -1;
static uint16_t m17_stream;
static uint16_t dcs_stream;
static uint32_t dmr_stream;
static int dmr_stage;                   /* 0=RPTL, 1=RPTK, 2=RPTC, 3=READY */
static uint32_t dmr_hs_id;
static char my_call[12];
static uint32_t my_dmr_id;
static uint8_t pkt[600];

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* ------------------------------------------------------------ tiny SHA-256 (DMR RPTK) */

static const uint32_t sha_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_one(const uint8_t *in, size_t len, uint8_t out[32])
{
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    uint8_t blk[128];
    size_t blen = (len + 9 <= 64) ? 64 : 128;

    memset(blk, 0, sizeof blk);
    if (len > 119)
        len = 119;
    memcpy(blk, in, len);
    blk[len] = 0x80;
    uint32_t bits = (uint32_t)(len * 8u);
    blk[blen - 4] = (uint8_t)(bits >> 24);
    blk[blen - 3] = (uint8_t)(bits >> 16);
    blk[blen - 2] = (uint8_t)(bits >> 8);
    blk[blen - 1] = (uint8_t)bits;

    for (size_t off = 0; off < blen; off += 64) {
        uint32_t w[64];

        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)blk[off + i * 4] << 24) | ((uint32_t)blk[off + i * 4 + 1] << 16) |
                   ((uint32_t)blk[off + i * 4 + 2] << 8) | blk[off + i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + sha_k[i] + w[i];
            uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    for (int i = 0; i < 8; i++) {
        out[i * 4]     = (uint8_t)(h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)h[i];
    }
}

/* ------------------------------------------------------------ helpers */

static void set_msg(const char *m)
{
    taskENTER_CRITICAL();
    format(st.msg, sizeof st.msg, "%s", m ? m : "");
    st.seq++;
    taskEXIT_CRITICAL();
}

static void set_state(enum dvgw_state s, const char *m)
{
    taskENTER_CRITICAL();
    st.state = s;
    if (m)
        format(st.msg, sizeof st.msg, "%s", m);
    st.seq++;
    taskEXIT_CRITICAL();
}

static void call_post_text(int mode, int field, const char *s)
{
    uint8_t p[POST_MAX];
    int n = 0;

    if (!s || !s[0])
        return;
    p[0] = (uint8_t)mode;
    p[1] = (uint8_t)field;
    while (s[n] && n < POST_MAX - 2) {
        int c = s[n] & 0xFF;
        p[2 + n] = (uint8_t)(c >= 0x20 && c < 0x7F ? c : ' ');
        n++;
    }
    call_rx_post(CI_TEXT, p, n + 2);
}

static void call_post_ids(int mode, int flags, uint32_t src, uint32_t dst, int x1, int x2)
{
    uint8_t p[10];

    p[0] = (uint8_t)mode;
    p[1] = (uint8_t)flags;
    p[2] = (uint8_t)(src >> 16);
    p[3] = (uint8_t)(src >> 8);
    p[4] = (uint8_t)src;
    p[5] = (uint8_t)(dst >> 16);
    p[6] = (uint8_t)(dst >> 8);
    p[7] = (uint8_t)dst;
    p[8] = (uint8_t)x1;
    p[9] = (uint8_t)x2;
    call_rx_post(CI_IDS, p, 10);
}

static void call_begin(int mode, const char *talker, const char *target, uint32_t src_id, int ts)
{
    uint8_t m = (uint8_t)mode;
    uint32_t t = now_ms();

    if (call_active && call_mode != mode) {
        uint8_t om = (uint8_t)call_mode;
        call_rx_post(CI_END, &om, 1);
        call_active = 0;
    }
    if (!call_active) {
        call_mode = mode;
        call_active = 1;
        call_rx_post(CI_ALIVE, &m, 1);
        alive_post_ms = t;
    }
    call_last_ms = t;
    taskENTER_CRITICAL();
    st.talking = 1;
    st.src_id = src_id;
    st.ts = ts;
    st.call_start_ms = t;
    if (talker && talker[0])
        format(st.talker, sizeof st.talker, "%s", talker);
    if (target && target[0])
        format(st.target, sizeof st.target, "%s", target);
    for (int i = 0; i < lh_n; i++)
        lh[i].active = 0;
    if (lh_n < DVGW_LH_MAX)
        lh_n++;
    for (int i = lh_n - 1; i > 0; i--)
        lh[i] = lh[i - 1];
    memset(&lh[0], 0, sizeof lh[0]);
    lh[0].valid = 1;
    lh[0].active = 1;
    lh[0].proto = cur.proto;
    lh[0].src_id = src_id;
    format(lh[0].call, sizeof lh[0].call, "%s", (talker && talker[0]) ? talker : "-");
    format(lh[0].target, sizeof lh[0].target, "%s", (target && target[0]) ? target : cur.name);
    lh[0].start_ms = t;
    lh[0].dur_s = 0;
    st.seq++;
    taskEXIT_CRITICAL();
}

static void call_end(void)
{
    uint32_t t = now_ms();

    if (call_active) {
        uint8_t m = (uint8_t)call_mode;
        call_rx_post(CI_END, &m, 1);
        call_active = 0;
    }
    taskENTER_CRITICAL();
    if (lh_n > 0 && lh[0].active) {
        lh[0].dur_s = (uint16_t)((t - lh[0].start_ms) / 1000u);
        lh[0].active = 0;
    }
    if (st.talking) {
        st.talking = 0;
        st.seq++;
    }
    taskEXIT_CRITICAL();
}

static void trim_copy(char *dst, int cap, const uint8_t *src, int len)
{
    int n = len;

    while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == 0))
        n--;
    if (n >= cap)
        n = cap - 1;
    for (int i = 0; i < n; i++) {
        uint8_t c = src[i];
        dst[i] = (c >= 0x20 && c < 0x7F) ? (char)c : ' ';
    }
    dst[n] = 0;
}

static void pad_space(uint8_t *dst, const char *src, int len)
{
    int i = 0;

    while (i < len && src && src[i]) {
        dst[i] = (uint8_t)src[i];
        i++;
    }
    while (i < len)
        dst[i++] = ' ';
}

/* M17 Base-40 alphabet */
static const char m17_b40[41] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";

static void m17_encode_call(const char *call, uint8_t out[6])
{
    uint64_t v = 0;
    int len = (int)strlen(call);

    if (len > 9)
        len = 9;
    for (int i = len - 1; i >= 0; i--) {
        int c = call[i];
        int idx = 0;
        if (c >= 'a' && c <= 'z')
            c -= 32;
        for (int k = 0; k < 40; k++) {
            if (m17_b40[k] == c) {
                idx = k;
                break;
            }
        }
        v = v * 40u + (uint64_t)idx;
    }
    for (int i = 5; i >= 0; i--) {
        out[i] = (uint8_t)(v & 0xFFu);
        v >>= 8;
    }
}

static void m17_decode_call(const uint8_t in[6], char out[12])
{
    uint64_t v = 0;
    int n = 0;

    for (int i = 0; i < 6; i++)
        v = (v << 8) | in[i];
    if (v == 0xFFFFFFFFFFFFULL) {
        format(out, 12, "@ALL");
        return;
    }
    while (v && n < 9) {
        out[n++] = m17_b40[v % 40u];
        v /= 40u;
    }
    while (n > 0 && out[n - 1] == ' ')
        n--;
    out[n] = 0;
}

/* Parse IPv4 literal a.b.c.d into host byte order; 1 if literal, 0 otherwise */
static int parse_ipv4(const char *s, uint32_t *out)
{
    uint32_t ip = 0;

    for (int part = 0; part < 4; part++) {
        uint32_t val = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            val = val * 10u + (uint32_t)(*s++ - '0');
            digits++;
            if (val > 255)
                return 0;
        }
        if (!digits)
            return 0;
        if (part < 3) {
            if (*s != '.')
                return 0;
            s++;
        } else if (*s != 0) {
            return 0;
        }
        ip = (ip << 8) | val;
    }
    *out = ip;
    return 1;
}

static void load_station_id(void)
{
    struct settings s;

    settings_get(&s);
    if (s.my_call[0]) {
        format(my_call, sizeof my_call, "%s", s.my_call);
    } else {
        format(my_call, sizeof my_call, "N0CALL");
    }
    my_dmr_id = s.dmr_id ? s.dmr_id : 2080001u;
    /* Homebrew MMDVM hotspot ID is 9 digits (DMR_ID * 100 + 1) when 7-digit ID */
    dmr_hs_id = my_dmr_id < 10000000u ? my_dmr_id * 100u + 1u : my_dmr_id;
    taskENTER_CRITICAL();
    st.hs_id = dmr_hs_id;
    format(st.my_call, sizeof st.my_call, "%s", my_call);
    taskEXIT_CRITICAL();
}

static int radio_mode_for_proto(int proto)
{
    switch (proto) {
    case DVGW_M17: return RADIO_M17;
    case DVGW_YSF: return RADIO_YSF;
    case DVGW_DCS: return RADIO_DV;
    case DVGW_DMR: return RADIO_DMR;
    default:       return RADIO_DMR;
    }
}

static int send_udp(const void *buf, int len)
{
    if (sock < 0)
        return -1;
    return sl_SendTo((_i16)sock, buf, (_i16)len, 0,
                     (const SlSockAddr_t *)&srv_addr, sizeof srv_addr);
}

/* ------------------------------------------------------------ protocol packets */

static void m17_send_conn(void)
{
    uint8_t b[11];

    memcpy(b, "CONN", 4);
    m17_encode_call(my_call, b + 4);
    b[10] = (uint8_t)(cur.module >= 'A' && cur.module <= 'Z' ? cur.module : 'C');
    send_udp(b, 11);
}

static void m17_send_disc(void)
{
    uint8_t b[10];

    memcpy(b, "DISC", 4);
    m17_encode_call(my_call, b + 4);
    send_udp(b, 10);
}

static void m17_send_pong(void)
{
    uint8_t b[10];

    memcpy(b, "PONG", 4);
    m17_encode_call(my_call, b + 4);
    send_udp(b, 10);
}

/* Extract DCS/XLX reflector 6-char base (e.g. "DCS033" or "XLX933") from entry name/host */
static void dcs_refl_name(char out[9])
{
    const char *src = cur.name;
    int i = 0;

    while (i < 6 && src[i] && src[i] != ' ' && src[i] != '.') {
        char c = src[i];
        if (c >= 'a' && c <= 'z')
            c -= 32;
        out[i++] = c;
    }
    while (i < 8)
        out[i++] = ' ';
    out[8] = 0;
}

static void dcs_send_conn(void)
{
    static uint8_t b[519];
    char rname[9];

    memset(b, 0, sizeof b);
    pad_space(b, my_call, 8);
    b[8] = 'C';
    b[9] = (uint8_t)(cur.module >= 'A' && cur.module <= 'Z' ? cur.module : 'C');
    b[10] = 11;
    dcs_refl_name(rname);
    memcpy(b + 11, rname, 8);
    send_udp(b, sizeof b);
}

static void dcs_send_keepalive(void)
{
    uint8_t b[17];
    char rname[9];

    pad_space(b, my_call, 8);
    b[8] = ' ';
    dcs_refl_name(rname);
    memcpy(b + 9, rname, 8);
    send_udp(b, 17);
}

static void dcs_send_disc(void)
{
    uint8_t b[19];
    char rname[9];

    memset(b, 0, sizeof b);
    pad_space(b, my_call, 8);
    b[8] = 'C';
    b[9] = ' ';
    b[10] = 0;
    dcs_refl_name(rname);
    memcpy(b + 11, rname, 8);
    send_udp(b, 19);
}

static void ysf_send_poll(void)
{
    uint8_t b[14];

    memcpy(b, "YSFP", 4);
    pad_space(b + 4, my_call, 10);
    send_udp(b, 14);
}

static void ysf_send_unlink(void)
{
    uint8_t b[14];

    memcpy(b, "YSFU", 4);
    pad_space(b + 4, my_call, 10);
    send_udp(b, 14);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void dmr_send_rptl(void)
{
    uint8_t b[8];

    memcpy(b, "RPTL", 4);
    put_be32(b + 4, dmr_hs_id);
    send_udp(b, 8);
}

static void dmr_send_rptk(const uint8_t salt[4])
{
    uint8_t buf[64], b[40];
    size_t plen = strlen(cur.pass);

    if (plen > 56)
        plen = 56;
    memcpy(buf, salt, 4);
    memcpy(buf + 4, cur.pass, plen);
    memcpy(b, "RPTK", 4);
    put_be32(b + 4, dmr_hs_id);
    sha256_one(buf, 4 + plen, b + 8);
    send_udp(b, 40);
}

static void dmr_send_rptc(void)
{
    static uint8_t b[302];

    memset(b, ' ', sizeof b);
    memcpy(b, "RPTC", 4);
    put_be32(b + 4, dmr_hs_id);
    pad_space(b + 8, my_call, 8);
    memcpy(b + 16, "433450000", 9);     /* RX freq */
    memcpy(b + 25, "433450000", 9);     /* TX freq */
    memcpy(b + 34, "01", 2);            /* power */
    memcpy(b + 36, "01", 2);            /* CC */
    memcpy(b + 38, "47.4700 ", 8);      /* lat */
    memcpy(b + 46, "-0.5500  ", 9);     /* lon */
    memcpy(b + 55, "000", 3);           /* height */
    pad_space(b + 58, "France", 20);
    pad_space(b + 78, "Open705 DVGW", 19);
    b[97] = '4';                        /* simplex hotspot (required by BrandMeister) */
    pad_space(b + 98, "https://github.com/Sebradio/Open705", 124);
    pad_space(b + 222, "20240101_Open705", 40);
    pad_space(b + 262, "MMDVM_HS_Hat", 40);
    send_udp(b, sizeof b);
}

static void dmr_send_tg_open(uint32_t tg)
{
    uint8_t b[55], lc[9], full[12];
    uint32_t sid = now_ms() ^ 0x5A3C1971u;

    if (!tg)
        return;
    dmr_lc_make(lc, DMR_FLCO_GROUP, 0, tg, my_dmr_id);

    /* ETSI TS 102 361-1 Voice LC Header burst (activates dynamic TG on BrandMeister) */
    memset(b, 0, sizeof b);
    memcpy(b, "DMRD", 4);
    b[4] = 0;                           /* seq 0 */
    b[5] = (uint8_t)(my_dmr_id >> 16);
    b[6] = (uint8_t)(my_dmr_id >> 8);
    b[7] = (uint8_t)my_dmr_id;
    b[8] = (uint8_t)(tg >> 16);
    b[9] = (uint8_t)(tg >> 8);
    b[10] = (uint8_t)tg;
    put_be32(b + 11, dmr_hs_id);
    b[15] = 0xA1;                       /* TS2, Group, Data Sync, Voice LC Header */
    put_be32(b + 16, sid);
    dmr_full_lc_make(lc, DMR_MASK_VOICE_LC_HEADER, full);
    dmr_burst_data(b + 20, full, 1, DMR_DT_VOICE_LC_HEADER, DMR_SYNC_MS_DATA);
    send_udp(b, sizeof b);

    /* ETSI Terminator LC burst */
    b[4] = 1;                           /* seq 1 */
    b[15] = 0xA2;                       /* TS2, Group, Data Sync, Terminator LC */
    dmr_full_lc_make(lc, DMR_MASK_TERMINATOR_LC, full);
    dmr_burst_data(b + 20, full, 1, DMR_DT_TERMINATOR_LC, DMR_SYNC_MS_DATA);
    send_udp(b, sizeof b);
}

static void dmr_send_rpto(void)
{
    uint8_t b[64];
    char opt[48];
    int n;

    if (!cur.tg)
        return;
    n = format(opt, sizeof opt, "TS2_1=%lu;", (unsigned long)cur.tg);
    memcpy(b, "RPTO", 4);
    put_be32(b + 4, dmr_hs_id);
    memcpy(b + 8, opt, (size_t)n);
    send_udp(b, 8 + n);
}

static void dmr_send_ping(void)
{
    uint8_t b[11];

    memcpy(b, "RPTPING", 7);
    put_be32(b + 7, dmr_hs_id);
    send_udp(b, 11);
}

static void dmr_send_close(void)
{
    uint8_t b[9];

    memcpy(b, "RPTCL", 5);
    put_be32(b + 5, dmr_hs_id);
    send_udp(b, 9);
}

/* ------------------------------------------------------------ RX packet handlers */

static void handle_m17(const uint8_t *p, int n)
{
    if (n >= 4 && !memcmp(p, "ACKN", 4)) {
        set_state(DVGW_CONNECTED, "Connecte (M17)");
        return;
    }
    if (n >= 4 && !memcmp(p, "NACK", 4)) {
        set_state(DVGW_ERROR, "M17 refuse (NACK)");
        return;
    }
    if (n >= 4 && !memcmp(p, "PING", 4)) {
        m17_send_pong();
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (M17)");
        return;
    }
    if (n >= 54 && !memcmp(p, "M17 ", 4)) {
        uint16_t sid = (uint16_t)((p[4] << 8) | p[5]);
        uint16_t fn = (uint16_t)((p[34] << 8) | p[35]);
        uint8_t f[9];
        char dst[12], src[12];

        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (M17)");
        m17_decode_call(p + 6, dst);
        m17_decode_call(p + 12, src);
        if (!call_active || sid != m17_stream) {
            m17_stream = sid;
            call_begin(CALL_M17, src[0] ? src : "M17", dst[0] ? dst : cur.name, 0, 0);
            call_post_text(CALL_M17, CALL_T_SRC, src);
            call_post_text(CALL_M17, CALL_T_DST, dst);
        } else {
            call_last_ms = now_ms();
        }
        memcpy(f, p + 36, 8);
        f[8] = 1;
        voc_feed_frame(4, f, 9);
        memcpy(f, p + 44, 8);
        f[8] = 1;
        voc_feed_frame(4, f, 9);
        taskENTER_CRITICAL();
        st.rx_frames += 2;
        taskEXIT_CRITICAL();
        if (fn & 0x8000u)
            call_end();
    }
}

static void handle_dcs(const uint8_t *p, int n)
{
    if (n == 14 && !memcmp(p + 10, "ACK", 3)) {
        set_state(DVGW_CONNECTED, "Connecte (D-STAR)");
        return;
    }
    if (n == 14 && !memcmp(p + 10, "NAK", 3)) {
        set_state(DVGW_ERROR, "DCS/XLX refuse (NAK)");
        return;
    }
    if (n == 22) {                      /* server ping */
        dcs_send_keepalive();
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (D-STAR)");
        return;
    }
    if (n >= 54 && !memcmp(p, "0001", 4)) {
        uint16_t sid = (uint16_t)(p[43] | ((uint16_t)p[44] << 8));
        uint8_t seq = p[45];            /* Wait: DCS packet: 0..3 "0001", 7..14 RPT2, 15..22 RPT1,
                                         * 23..30 UR, 31..38 MY1, 39..42 MY2, 43..44 streamID, 45 seq, 46..54 AMBE */
        char my1[12], ur[12], rpt1[12], rpt2[12];
        int ambe_off = 46;

        /* Standard DCS 100-byte packet (MMDVM/xlxd):
         * 0..3 "0001", 4..6 flags, 7..14 RPT2, 15..22 RPT1, 23..30 UR,
         * 31..38 MY1, 39..42 MY2, 43..44 StreamID (LE), 45 packet seq (bit 6 = last),
         * 46..54 AMBE (9 bytes), 55..57 slow data (3 bytes) */
        if (n < 55)
            return;
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (D-STAR)");
        trim_copy(rpt2, sizeof rpt2, p + 7, 8);
        trim_copy(rpt1, sizeof rpt1, p + 15, 8);
        trim_copy(ur, sizeof ur, p + 23, 8);
        trim_copy(my1, sizeof my1, p + 31, 8);
        if (!call_active || sid != dcs_stream) {
            dcs_stream = sid;
            call_begin(CALL_DSTAR, my1[0] ? my1 : "D-STAR", ur[0] ? ur : cur.name, 0, 0);
            call_post_text(CALL_DSTAR, CALL_T_SRC, my1);
            call_post_text(CALL_DSTAR, CALL_T_DST, ur);
            call_post_text(CALL_DSTAR, CALL_T_RPT1, rpt1);
            call_post_text(CALL_DSTAR, CALL_T_RPT2, rpt2);
        } else {
            call_last_ms = now_ms();
        }
        voc_feed_frame(2, p + ambe_off, 9);
        taskENTER_CRITICAL();
        st.rx_frames++;
        taskEXIT_CRITICAL();
        if (seq & 0x40u)
            call_end();
    }
}

static void handle_ysf(const uint8_t *p, int n)
{
    if (n >= 4 && !memcmp(p, "YSFP", 4)) {
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (YSF)");
        return;
    }
    if (n >= 155 && !memcmp(p, "YSFD", 4)) {
        char src[12], dst[12];
        int eot = p[34] & 1;
        int is_new = !call_active;

        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (YSF)");
        trim_copy(src, sizeof src, p + 14, 10);
        trim_copy(dst, sizeof dst, p + 24, 10);
        if (is_new || (src[0] && strcmp(st.talker, src) != 0)) {
            call_begin(CALL_YSF, src[0] ? src : "YSF", dst[0] ? dst : cur.name, 0, 0);
            call_post_text(CALL_YSF, CALL_T_SRC, src);
            call_post_text(CALL_YSF, CALL_T_DST, dst);
        } else {
            call_last_ms = now_ms();
        }
        voc_feed_ysf_frame(p + 35, is_new);
        taskENTER_CRITICAL();
        st.rx_frames += 5;
        taskEXIT_CRITICAL();
        if (eot)
            call_end();
    }
}

static void handle_dmr(const uint8_t *p, int n)
{
    if (n >= 6 && !memcmp(p, "RPTACK", 6)) {
        if (dmr_stage == 0 && n >= 10) {
            dmr_send_rptk(p + 6);
            dmr_stage = 1;
            set_msg("Auth DMR (RPTK)...");
        } else if (dmr_stage == 1) {
            dmr_send_rptc();
            dmr_stage = 2;
            set_msg("Config DMR (RPTC)...");
        } else if (dmr_stage == 2) {
            dmr_stage = 3;
            if (cur.tg) {
                dmr_send_rpto();
                dmr_send_tg_open(cur.tg);
            }
            set_state(DVGW_CONNECTED, "Connecte (DMR)");
            ka_at = now_ms();
        }
        return;
    }
    if (n >= 6 && !memcmp(p, "MSTNAK", 6)) {
        dmr_stage = 0;
        set_state(DVGW_ERROR, "DMR refuse (ID/MDP)");
        retry_at = now_ms();
        return;
    }
    if (n >= 7 && !memcmp(p, "MSTPONG", 7)) {
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (DMR)");
        return;
    }
    if (n >= 55 && !memcmp(p, "DMRD", 4)) {
        uint32_t src = ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
        uint32_t dst = ((uint32_t)p[8] << 16) | ((uint32_t)p[9] << 8) | p[10];
        uint8_t fl = p[15];
        int ts = (fl & 0x80u) ? 2 : 1;
        int priv = (fl & 0x40u) ? 1 : 0;
        int ftype = (fl >> 4) & 3;      /* 0=voice sync, 1=voice, 2=data sync */
        int dtype = fl & 0x0Fu;
        uint32_t sid = ((uint32_t)p[16] << 24) | ((uint32_t)p[17] << 16) |
                       ((uint32_t)p[18] << 8) | p[19];

        if (ftype == 2 && dtype == 2) { /* terminator LC */
            call_end();
            return;
        }
        if (ftype != 2) {               /* voice burst */
            char t_src[24], t_dst[24];

            format(t_src, sizeof t_src, "%lu", (unsigned long)src);
            format(t_dst, sizeof t_dst, "%s %lu", priv ? "PC" : "TG", (unsigned long)dst);
            if (!call_active || sid != dmr_stream) {
                dmr_stream = sid;
                call_begin(CALL_DMR, t_src, t_dst, src, ts);
                call_post_ids(CALL_DMR, priv ? 0 : CALL_GROUP, src, dst, ts, 1);
            } else {
                call_last_ms = now_ms();
            }
            voc_feed_dmr_burst(p + 20);
            taskENTER_CRITICAL();
            st.rx_frames += 3;
            taskEXIT_CRITICAL();
        }
    }
}

/* ------------------------------------------------------------ socket lifecycle */

static void close_socket(int send_bye)
{
    if (sock >= 0) {
        if (send_bye) {
            switch (cur.proto) {
            case DVGW_M17: m17_send_disc(); break;
            case DVGW_DCS: dcs_send_disc(); break;
            case DVGW_YSF: ysf_send_unlink(); break;
            case DVGW_DMR: dmr_send_close(); break;
            }
        }
        sl_Close((_i16)sock);
        sock = -1;
    }
    call_end();
    voc_set_rf_mute(0);
    if (saved_mode >= 0 && radio.mode != saved_mode) {
        radio_request(radio.hz, saved_mode);
        saved_mode = -1;
    }
}

static void start_connection(void)
{
    SlSockNonblocking_t nb = { .NonBlockingEnabled = 1 };
    _u32 ip = 0;

    close_socket(0);
    load_station_id();
    set_state(DVGW_RESOLVING, "Resolution DNS...");
    if (parse_ipv4(cur.host, &ip)) {
        srv_ip = ip;
    } else {
        _i16 r = sl_NetAppDnsGetHostByName((_i8 *)cur.host, (_u16)strlen(cur.host),
                                           &ip, SL_AF_INET);
        if (r < 0 || !ip) {
            set_state(DVGW_ERROR, "Erreur DNS");
            retry_at = now_ms();
            return;
        }
        srv_ip = ip;
    }

    sock = sl_Socket(SL_AF_INET, SL_SOCK_DGRAM, 0);
    if (sock < 0) {
        set_state(DVGW_ERROR, "Erreur socket UDP");
        retry_at = now_ms();
        return;
    }
    sl_SetSockOpt((_i16)sock, SL_SOL_SOCKET, SL_SO_NONBLOCKING, &nb, sizeof nb);

    memset(&srv_addr, 0, sizeof srv_addr);
    srv_addr.sin_family = SL_AF_INET;
    srv_addr.sin_port = sl_Htons(cur.port);
    srv_addr.sin_addr.s_addr = sl_Htonl(srv_ip);

    /* Switch radio to matching DV mode so SHARC plays ARM vocoder silently without FM hiss */
    int want_mode = radio_mode_for_proto(cur.proto);
    if (saved_mode < 0 && !RADIO_MODE_DV(radio.mode))
        saved_mode = radio.mode;
    voc_set_rf_mute(1);
    if (radio.mode != want_mode)
        radio_request(radio.hz ? radio.hz : 433450000u, want_mode);

    dmr_stage = 0;
    m17_stream = dcs_stream = 0;
    dmr_stream = 0;
    ka_at = now_ms();
    retry_at = 0;
    set_state(DVGW_CONNECTING, "Connexion...");

    switch (cur.proto) {
    case DVGW_M17: m17_send_conn(); break;
    case DVGW_DCS: dcs_send_conn(); break;
    case DVGW_YSF: ysf_send_poll(); break;
    case DVGW_DMR: dmr_send_rptl(); break;
    }
}

int dvgw_poll(int wifi_connected)
{
    int busy = 0;

    if (req_stop) {
        req_stop = 0;
        req_connect = 0;
        cur_idx = -1;
        close_socket(wifi_connected);
        taskENTER_CRITICAL();
        st.active_idx = -1;
        st.state = DVGW_OFF;
        st.talking = 0;
        format(st.msg, sizeof st.msg, "Deconnecte");
        st.seq++;
        taskEXIT_CRITICAL();
        return 0;
    }

    if (req_connect) {
        int idx = req_idx;
        req_connect = 0;
        if (idx >= 0 && idx < n_entries) {
            close_socket(wifi_connected);
            taskENTER_CRITICAL();
            cur = entries[idx];
            cur_idx = idx;
            st.active_idx = idx;
            st.proto = cur.proto;
            format(st.name, sizeof st.name, "%s", cur.name);
            format(st.host, sizeof st.host, "%s", cur.host);
            st.port = cur.port;
            st.module = cur.module;
            st.tg = cur.tg;
            st.talking = 0;
            st.talker[0] = 0;
            st.target[0] = 0;
            st.rx_pkts = 0;
            st.rx_frames = 0;
            st.seq++;
            taskEXIT_CRITICAL();
            if (!wifi_connected) {
                set_state(DVGW_WAIT_WIFI, "Attente Wi-Fi...");
                return 0;
            }
            start_connection();
            return 1;
        }
    }

    if (cur_idx < 0)
        return 0;

    /* Live DMR TG retune without reconnecting */
    if (req_tg_flag) {
        uint32_t new_tg = req_tg;
        req_tg_flag = 0;
        if (cur.proto == DVGW_DMR && new_tg) {
            cur.tg = new_tg;
            call_end();
            taskENTER_CRITICAL();
            st.tg = new_tg;
            st.talker[0] = 0;
            st.target[0] = 0;
            st.src_id = 0;
            format(st.msg, sizeof st.msg, "TG %lu ouvert", (unsigned long)new_tg);
            st.seq++;
            taskEXIT_CRITICAL();
            if (sock >= 0 && dmr_stage == 3) {
                dmr_send_rpto();
                dmr_send_tg_open(new_tg);
                busy = 1;
            }
        }
    }

    /* Live M17/DCS module retune */
    if (req_mod_flag) {
        char m = req_mod;
        req_mod_flag = 0;
        if ((cur.proto == DVGW_M17 || cur.proto == DVGW_DCS) && m >= 'A' && m <= 'Z' && m != cur.module) {
            close_socket(wifi_connected);
            cur.module = m;
            taskENTER_CRITICAL();
            st.module = m;
            st.seq++;
            taskEXIT_CRITICAL();
            if (wifi_connected) {
                start_connection();
                return 1;
            }
        }
    }

    if (!wifi_connected) {
        if (sock >= 0)
            close_socket(0);
        if (st.state != DVGW_WAIT_WIFI)
            set_state(DVGW_WAIT_WIFI, "Attente Wi-Fi...");
        return 0;
    }

    if (sock < 0) {
        if (!retry_at || now_ms() - retry_at >= RETRY_MS) {
            start_connection();
            return 1;
        }
        return 0;
    }

    /* Keepalive */
    uint32_t t = now_ms();
    if (t - ka_at >= KEEPALIVE_MS) {
        ka_at = t;
        switch (cur.proto) {
        case DVGW_M17:
            if (st.state != DVGW_CONNECTED)
                m17_send_conn();
            break;
        case DVGW_DCS:
            if (st.state != DVGW_CONNECTED)
                dcs_send_conn();
            else
                dcs_send_keepalive();
            break;
        case DVGW_YSF:
            ysf_send_poll();
            break;
        case DVGW_DMR:
            if (dmr_stage < 3) {
                dmr_stage = 0;
                dmr_send_rptl();
            } else {
                dmr_send_ping();
            }
            break;
        }
    }

    /* Drain incoming UDP packets (up to 16 per poll) */
    for (int k = 0; k < 16; k++) {
        SlSockAddrIn_t from;
        SlSocklen_t flen = sizeof from;
        _i16 r = sl_RecvFrom((_i16)sock, pkt, sizeof pkt, 0, (SlSockAddr_t *)&from, &flen);

        if (r <= 0)
            break;
        busy = 1;
        taskENTER_CRITICAL();
        st.rx_pkts++;
        taskEXIT_CRITICAL();
        switch (cur.proto) {
        case DVGW_M17: handle_m17(pkt, r); break;
        case DVGW_DCS: handle_dcs(pkt, r); break;
        case DVGW_YSF: handle_ysf(pkt, r); break;
        case DVGW_DMR: handle_dmr(pkt, r); break;
        }
    }

    /* Call keep-alive / timeout */
    t = now_ms();
    if (call_active) {
        if (t - call_last_ms >= CALL_IDLE_MS) {
            call_end();
        } else if (t - alive_post_ms >= ALIVE_POST_MS) {
            uint8_t m = (uint8_t)call_mode;
            call_rx_post(CI_ALIVE, &m, 1);
            alive_post_ms = t;
        }
    }
    return busy;
}

void dvgw_lost(void)
{
    if (sock >= 0) {
        sl_Close((_i16)sock);
        sock = -1;
    }
    call_end();
    voc_set_rf_mute(0);
    if (cur_idx >= 0)
        set_state(DVGW_WAIT_WIFI, "Wi-Fi coupe");
}

/* ------------------------------------------------------------ public API */

static void ensure_defaults(void)
{
    if (!loaded) {
        taskENTER_CRITICAL();
        if (!loaded) {
            n_entries = N_DEFAULTS;
            memcpy(entries, defaults, sizeof defaults);
            loaded = 1;
        }
        taskEXIT_CRITICAL();
    }
}

int dvgw_count(void)
{
    ensure_defaults();
    return n_entries;
}

int dvgw_get(int idx, struct dvgw_entry *out)
{
    ensure_defaults();
    if (idx < 0 || idx >= n_entries || !out)
        return 0;
    taskENTER_CRITICAL();
    *out = entries[idx];
    taskEXIT_CRITICAL();
    return 1;
}

const char *dvgw_proto_name(int proto)
{
    switch (proto) {
    case DVGW_M17: return "M17";
    case DVGW_YSF: return "YSF";
    case DVGW_DCS: return "D-STAR";
    case DVGW_DMR: return "DMR";
    default:       return "?";
    }
}

const char *dvgw_state_name(enum dvgw_state s)
{
    switch (s) {
    case DVGW_OFF:        return "OFF";
    case DVGW_WAIT_WIFI:  return "WIFI?";
    case DVGW_RESOLVING:  return "DNS...";
    case DVGW_CONNECTING: return "CONN...";
    case DVGW_CONNECTED:  return "CONNECTE";
    case DVGW_ERROR:      return "ERREUR";
    default:              return "?";
    }
}

int dvgw_connect(int idx)
{
    ensure_defaults();
    if (idx < 0 || idx >= n_entries)
        return -1;
    req_stop = 0;
    req_idx = idx;
    req_connect = 1;
    nwp_wake();
    return 0;
}

void dvgw_disconnect(void)
{
    req_connect = 0;
    req_tg_flag = 0;
    req_mod_flag = 0;
    req_stop = 1;
    nwp_wake();
}

int dvgw_set_tg(uint32_t tg)
{
    ensure_defaults();
    if (!tg || tg > 16777215u)
        return -1;
    taskENTER_CRITICAL();
    int on_dmr = (st.active_idx >= 0 && st.proto == DVGW_DMR);
    taskEXIT_CRITICAL();
    if (on_dmr) {
        req_tg = tg;
        req_tg_flag = 1;
        nwp_wake();
        return 0;
    }
    for (int i = 0; i < n_entries; i++) {
        if (entries[i].proto == DVGW_DMR) {
            taskENTER_CRITICAL();
            entries[i].tg = tg;
            taskEXIT_CRITICAL();
            return dvgw_connect(i);
        }
    }
    return -1;
}

int dvgw_set_module(char mod)
{
    if (mod >= 'a' && mod <= 'z')
        mod -= 32;
    if (mod < 'A' || mod > 'Z')
        return -1;
    req_mod = mod;
    req_mod_flag = 1;
    nwp_wake();
    return 0;
}

int dvgw_status_get(struct dvgw_status *out)
{
    if (!out)
        return 0;
    taskENTER_CRITICAL();
    *out = st;
    taskEXIT_CRITICAL();
    return 1;
}

int dvgw_lh_get(struct dvgw_lh *out, int max)
{
    int n;
    uint32_t t = now_ms();

    if (!out || max <= 0)
        return 0;
    taskENTER_CRITICAL();
    n = lh_n < max ? lh_n : max;
    for (int i = 0; i < n; i++) {
        out[i] = lh[i];
        if (out[i].active)
            out[i].dur_s = (uint16_t)((t - out[i].start_ms) / 1000u);
    }
    taskEXIT_CRITICAL();
    return n;
}

/* ------------------------------------------------------------ \IC-705\DVGW.TXT (remote_task) */

static int parse_proto(const char *s)
{
    if (same_text(s, "M17"))
        return DVGW_M17;
    if (same_text(s, "YSF") || same_text(s, "C4FM"))
        return DVGW_YSF;
    if (same_text(s, "DCS") || same_text(s, "XLX") || same_text(s, "DSTAR") || same_text(s, "D-STAR"))
        return DVGW_DCS;
    if (same_text(s, "DMR"))
        return DVGW_DMR;
    return -1;
}

static char *next_csv(char **pp)
{
    char *s = *pp;

    if (!s)
        return 0;
    char *c = s;
    while (*c && *c != ',')
        c++;
    if (*c == ',') {
        *c = 0;
        *pp = c + 1;
    } else {
        *pp = 0;
    }
    while (*s == ' ' || *s == '\t')
        s++;
    int len = (int)strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
        s[--len] = 0;
    return s;
}

static void save_file(void)
{
    static char buf[2048] __attribute__((aligned(4)));
    int n = 0;

    if (!ic705_dir && card_open())
        return;
    n += format(buf + n, sizeof buf - n,
                "# Open705 DV Gateway presets: PROTO,NAME,HOST,PORT,MOD_OR_TG,PASS\r\n");
    for (int i = 0; i < n_entries && n < (int)sizeof buf - 128; i++) {
        struct dvgw_entry e = entries[i];
        const char *pn = e.proto == DVGW_M17 ? "M17" : e.proto == DVGW_YSF ? "YSF" :
                         e.proto == DVGW_DCS ? "DCS" : "DMR";
        if (e.proto == DVGW_DMR)
            n += format(buf + n, sizeof buf - n, "%s,%s,%s,%u,%lu,%s\r\n",
                        pn, e.name, e.host, (unsigned)e.port, (unsigned long)e.tg, e.pass);
        else if (e.proto == DVGW_M17 || e.proto == DVGW_DCS)
            n += format(buf + n, sizeof buf - n, "%s,%s,%s,%u,%c,\r\n",
                        pn, e.name, e.host, (unsigned)e.port, e.module ? e.module : 'C');
        else
            n += format(buf + n, sizeof buf - n, "%s,%s,%s,%u,,\r\n",
                        pn, e.name, e.host, (unsigned)e.port);
    }
    fat_write(ic705_dir, DVGW_FILE, (const uint8_t *)buf, (uint32_t)n, 0x5B87, 0);
}

void dvgw_file_load(void)
{
    static char buf[2048];
    uint32_t cl, sz;
    int r;

    ensure_defaults();
    if (!ic705_dir && card_open())
        return;
    r = fat_find_in(ic705_dir, DVGW_FILE, 0, &cl, &sz);
    if (r == E_NOFILE) {
        save_file();                    /* create starter DVGW.TXT on SD */
        return;
    }
    if (r || sz == 0 || sz >= sizeof buf)
        return;
    if (fat_load(cl, sz, (uint8_t *)buf, sizeof buf - 1))
        return;
    buf[sz] = 0;

    struct dvgw_entry parsed[DVGW_MAX];
    int count = 0;
    char *p = buf;
    while (*p && count < DVGW_MAX) {
        char *line = p;
        while (*p && *p != '\r' && *p != '\n')
            p++;
        if (*p)
            *p++ = 0;
        while (*p == '\r' || *p == '\n')
            p++;
        while (*line == ' ' || *line == '\t')
            line++;
        if (!*line || *line == '#')
            continue;
        char *curp = line;
        char *f_proto = next_csv(&curp);
        char *f_name  = next_csv(&curp);
        char *f_host  = next_csv(&curp);
        char *f_port  = next_csv(&curp);
        char *f_arg   = next_csv(&curp);
        char *f_pass  = next_csv(&curp);
        int pr = f_proto ? parse_proto(f_proto) : -1;
        int ok = 1;
        uint32_t port = f_port ? parse_number(f_port, 10, &ok) : 0;

        if (pr < 0 || !f_name || !f_name[0] || !f_host || !f_host[0] || !ok || !port || port > 65535)
            continue;
        struct dvgw_entry e;
        memset(&e, 0, sizeof e);
        e.proto = (uint8_t)pr;
        format(e.name, sizeof e.name, "%s", f_name);
        format(e.host, sizeof e.host, "%s", f_host);
        e.port = (uint16_t)port;
        if (pr == DVGW_DMR) {
            int ok2 = 1;
            e.tg = (f_arg && f_arg[0]) ? parse_number(f_arg, 10, &ok2) : 0;
            if (!ok2)
                e.tg = 0;
            if (f_pass)
                format(e.pass, sizeof e.pass, "%s", f_pass);
        } else if (pr == DVGW_M17 || pr == DVGW_DCS) {
            char c = (f_arg && f_arg[0]) ? f_arg[0] : 'C';
            if (c >= 'a' && c <= 'z')
                c -= 32;
            e.module = (c >= 'A' && c <= 'Z') ? c : 'C';
        }
        parsed[count++] = e;
    }
    if (count > 0) {
        taskENTER_CRITICAL();
        n_entries = count;
        memcpy(entries, parsed, (size_t)count * sizeof parsed[0]);
        loaded = 1;
        taskEXIT_CRITICAL();
        LOGI("loaded %d presets from %s", count, DVGW_FILE);
    }
}

void dvgw_file_poll(void)
{
    if (file_reload_req) {
        file_reload_req = 0;
        dvgw_file_load();
    }
    if (file_save_req) {
        file_save_req = 0;
        save_file();
    }
}

void dvgw_request_reload(void) { file_reload_req = 1; }
void dvgw_request_save(void)   { file_save_req = 1; }
