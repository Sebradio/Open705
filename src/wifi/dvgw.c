/* Wi-Fi Digital Voice Gateway (dvgw.h): RX + 0W RF Network TX for all Pi-Star modes.
 *
 * Pure integer C (zero VFP/NEON in wifi_task). All sockets are non-blocking UDP
 * on TI SimpleLink, polled alongside netcon_poll() in wifi_task.
 * RX voice frames -> voc_task (voc_cmd.h) + call_rx_post().
 * TX voice frames <- voc_task (ambe_enc / c2enc / imbe_enc) via lock-free ring txq. */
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
#include "../modes/ysf_core.h"
#include <ti/drivers/net/wifi/simplelink.h>

#define CI_ALIVE 1
#define CI_END   2
#define CI_IDS   3
#define CI_TEXT  4

#define KEEPALIVE_MS  5000u
#define CALL_IDLE_MS  1200u
#define RETRY_MS      4000u
#define ALIVE_POST_MS 450u
#define TX_TOT_MS     180000u           /* 180 s network TX safety timeout */

/* Verified starter catalog from official Pi-Star host lists (pistar.uk/downloads) */
static const struct dvgw_entry defaults[] = {
    /* DMR */
    { DVGW_DMR,  "BM 2081 France",   "2081.master.brandmeister.network", 62031, ' ', 208,   "passw0rd" },
    { DVGW_DMR,  "BM 2081 RI49",     "2081.master.brandmeister.network", 62031, ' ', 20899, "passw0rd" },
    { DVGW_DMR,  "BM 2082 France",   "2082.master.brandmeister.network", 62031, ' ', 208,   "passw0rd" },
    { DVGW_DMR,  "FreeDMR France",   "alpes-grenoble.ovh",               62031, ' ', 208,   "passw0rd" },
    { DVGW_DMR,  "ADN 2081 Franco",  "2081.adn.systems",                 62031, ' ', 208,   "passw0rd" },
    { DVGW_DMR,  "TGIF Network",     "tgif.network",                     62031, ' ', 31665, "passw0rd" },
    /* YSF */
    { DVGW_YSF,  "FR-YSF-France",    "5.196.88.239",                     42000, ' ', 0,     "" },
    { DVGW_YSF,  "FR-YSF-LinuxFr",   "82.65.127.86",                     42000, ' ', 0,     "" },
    { DVGW_YSF,  "US-North America", "44.15.64.11",                      42000, ' ', 0,     "" },
    /* D-STAR (DCS / XLX / DPlus REF) */
    { DVGW_DCS,  "DCS033 C (FR)",    "164.132.230.151",                  30051, 'C', 0,     "" },
    { DVGW_DCS,  "XLX208 C (FR)",    "51.68.235.95",                     30051, 'C', 0,     "" },
    { DVGW_DCS,  "XLX933 C (FR)",    "51.254.33.194",                    30051, 'C', 0,     "" },
    { DVGW_REF,  "REF014 C (FR)",    "192.155.87.220",                   20001, 'C', 0,     "" },
    { DVGW_REF,  "REF001 C (World)", "104.237.157.7",                    20001, 'C', 0,     "" },
    /* M17 */
    { DVGW_M17,  "M17-FRA C",        "m17-fra.f5dan.fr",                 17100, 'C', 0,     "" },
    { DVGW_M17,  "M17-M17 C World",  "107.191.121.105",                  17000, 'C', 0,     "" },
    /* P25 */
    { DVGW_P25,  "P25 10200 World",  "44.15.64.11",                      41000, ' ', 10200, "" },
    /* NXDN */
    { DVGW_NXDN, "NXDN 65000 World", "176.9.1.168",                      41400, ' ', 65000, "" },
};
#define N_DEFAULTS ((int)(sizeof defaults / sizeof defaults[0]))

static struct dvgw_entry entries[DVGW_MAX];
static int n_entries;
static int loaded;

/* Control flags (GUI / PTT / console -> wifi_task) */
static volatile int req_idx = -1;
static volatile int req_connect;
static volatile int req_stop;
static volatile uint32_t req_tg;
static volatile int req_tg_flag;
static volatile char req_mod;
static volatile int req_mod_flag;
static volatile int tx_want;            /* 1 = PTT pressed, 0 = released */

/* Lock-free TX frame queue (voc_task -> wifi_task) */
#define TXQ_N 32
struct tx_item {
    uint8_t proto, n, eot;
    uint8_t b[18];
};
static struct tx_item txq[TXQ_N];
static volatile uint32_t txq_wr, txq_rd;

/* SD flags (GUI / console -> remote_task) */
static volatile int file_reload_req;
static volatile int file_save_req;

/* Last Heard ring */
static struct dvgw_lh lh[DVGW_LH_MAX];
static int lh_n;

/* Snapshot shared with GUI / console */
static struct dvgw_status st = { .active_idx = -1 };

/* wifi_task private state */
static int sock = -1;
static struct dvgw_entry cur;
static int cur_idx = -1;
static uint32_t srv_ip;
static SlSockAddrIn_t srv_addr;
static uint32_t ka_at, retry_at, call_last_ms, alive_post_ms;
static int call_active, call_mode;
static int saved_mode = -1;
static uint16_t m17_stream, dcs_stream, ref_stream;
static uint32_t dmr_stream;
static int dmr_stage;                   /* 0=RPTL, 1=RPTK, 2=RPTC, 3=READY */
static int ref_stage;                   /* 0=connect, 1=login, 2=READY */
static uint32_t dmr_hs_id;
static char my_call[12];
static uint32_t my_dmr_id;
static uint8_t pkt[600];

/* TX packet assembler state (wifi_task only) */
static int tx_active;
static uint32_t tx_t0;
static uint32_t tx_sid;
static uint16_t tx_seq;
static uint8_t tx_batch[5][18];
static int tx_batch_n;
static int tx_dmr_pos;                  /* 0..5 within DMR superframe A..F */
static uint8_t tx_dmr_lc[9];
static uint8_t tx_dmr_emb[4][4];
static uint8_t tx_ysf_fn;
static uint8_t tx_p25_rec;              /* 0..17 within LDU1+LDU2 */
static uint8_t tx_ysf_dib[YSF_FRAME_DIBITS];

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

static const char m17_b40[41] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";

static void m17_encode_call(const char *call, uint8_t out[6])
{
    uint64_t v = 0;
    int len = (int)strlen(call);

    if (len > 9)
        len = 9;
    for (int i = len - 1; i >= 0; i--) {
        int c = call[i], idx = 0;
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
    if (s.my_call[0])
        format(my_call, sizeof my_call, "%s", s.my_call);
    else
        format(my_call, sizeof my_call, "N0CALL");
    my_dmr_id = s.dmr_id ? s.dmr_id : 2080001u;
    dmr_hs_id = my_dmr_id < 10000000u ? my_dmr_id * 100u + 1u : my_dmr_id;
    taskENTER_CRITICAL();
    st.hs_id = dmr_hs_id;
    format(st.my_call, sizeof st.my_call, "%s", my_call);
    taskEXIT_CRITICAL();
}

static int radio_mode_for_proto(int proto)
{
    switch (proto) {
    case DVGW_M17:  return RADIO_M17;
    case DVGW_YSF:  return RADIO_YSF;
    case DVGW_DCS:
    case DVGW_REF:  return RADIO_DV;
    case DVGW_P25:  return RADIO_P25;
    case DVGW_NXDN: return RADIO_NXDN48;
    default:        return RADIO_DMR;
    }
}

static int send_udp(const void *buf, int len)
{
    if (sock < 0)
        return -1;
    return sl_SendTo((_i16)sock, buf, (_i16)len, 0,
                     (const SlSockAddr_t *)&srv_addr, sizeof srv_addr);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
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

static void refl_base6(char out[9])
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
    refl_base6(rname);
    memcpy(b + 11, rname, 8);
    send_udp(b, sizeof b);
}

static void dcs_send_keepalive(void)
{
    uint8_t b[17];
    char rname[9];

    pad_space(b, my_call, 8);
    b[8] = ' ';
    refl_base6(rname);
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
    refl_base6(rname);
    memcpy(b + 11, rname, 8);
    send_udp(b, 19);
}

/* D-STAR DPlus REF (UDP 20001) */
static void ref_send_conn(void)
{
    static const uint8_t b[5] = { 0x05, 0x00, 0x18, 0x00, 0x01 };
    send_udp(b, 5);
}

static void ref_send_login(void)
{
    uint8_t b[28];

    memset(b, 0, sizeof b);
    b[0] = 0x1C; b[1] = 0xC0; b[2] = 0x04; b[3] = 0x00;
    pad_space(b + 4, my_call, 16);
    memcpy(b + 20, "DV019999", 8);
    send_udp(b, 28);
}

static void ref_send_ka(void)
{
    static const uint8_t b[3] = { 0x03, 0x60, 0x00 };
    send_udp(b, 3);
}

static void ref_send_disc(void)
{
    static const uint8_t b[5] = { 0x05, 0x00, 0x18, 0x00, 0x00 };
    send_udp(b, 5);
}

/* YSF */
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

/* P25 Reflector (UDP 41000) */
static void p25_send_poll(void)
{
    uint8_t b[11];

    b[0] = 0xF0;
    pad_space(b + 1, my_call, 10);
    send_udp(b, 11);
}

static void p25_send_unlink(void)
{
    uint8_t b[11];

    b[0] = 0xF1;
    pad_space(b + 1, my_call, 10);
    send_udp(b, 11);
}

/* NXDN Reflector (UDP 41400) */
static void nxdn_send_poll(void)
{
    uint8_t b[17];
    uint16_t tg = (uint16_t)(cur.tg ? cur.tg : 65000u);

    memcpy(b, "NXDNP", 5);
    pad_space(b + 5, my_call, 10);
    b[15] = (uint8_t)(tg >> 8);
    b[16] = (uint8_t)tg;
    send_udp(b, 17);
}

static void nxdn_send_unlink(void)
{
    uint8_t b[17];
    uint16_t tg = (uint16_t)(cur.tg ? cur.tg : 65000u);

    memcpy(b, "NXDNU", 5);
    pad_space(b + 5, my_call, 10);
    b[15] = (uint8_t)(tg >> 8);
    b[16] = (uint8_t)tg;
    send_udp(b, 17);
}

/* DMR Homebrew MMDVM */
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
    memcpy(b + 16, "433450000", 9);
    memcpy(b + 25, "433450000", 9);
    memcpy(b + 34, "01", 2);
    memcpy(b + 36, "01", 2);
    memcpy(b + 38, "47.4700 ", 8);
    memcpy(b + 46, "-0.5500  ", 9);
    memcpy(b + 55, "000", 3);
    pad_space(b + 58, "France", 20);
    pad_space(b + 78, "Open705 MMDVM", 19);
    b[97] = '4';
    pad_space(b + 98, "https://github.com/Sebradio/Open705", 124);
    pad_space(b + 222, "20240101_Open705", 40);
    pad_space(b + 262, "MMDVM_HS_Hat", 40);
    send_udp(b, sizeof b);
}

static void dmr_send_lc_pair(uint32_t tg, int priv)
{
    uint8_t b[55], lc[9], full[12];
    uint32_t sid = now_ms() ^ (tg * 2654435761u);

    if (!tg)
        return;
    dmr_lc_make(lc, priv ? DMR_FLCO_UNIT : DMR_FLCO_GROUP, 0, tg, my_dmr_id);
    memset(b, 0, sizeof b);
    memcpy(b, "DMRD", 4);
    b[4] = 0;
    b[5] = (uint8_t)(my_dmr_id >> 16);
    b[6] = (uint8_t)(my_dmr_id >> 8);
    b[7] = (uint8_t)my_dmr_id;
    b[8] = (uint8_t)(tg >> 16);
    b[9] = (uint8_t)(tg >> 8);
    b[10] = (uint8_t)tg;
    put_be32(b + 11, dmr_hs_id);
    b[15] = priv ? 0xE1 : 0xA1;
    put_be32(b + 16, sid);
    dmr_full_lc_make(lc, DMR_MASK_VOICE_LC_HEADER, full);
    dmr_burst_data(b + 20, full, 1, DMR_DT_VOICE_LC_HEADER, DMR_SYNC_MS_DATA);
    send_udp(b, sizeof b);

    b[4] = 1;
    b[15] = priv ? 0xE2 : 0xA2;
    dmr_full_lc_make(lc, DMR_MASK_TERMINATOR_LC, full);
    dmr_burst_data(b + 20, full, 1, DMR_DT_TERMINATOR_LC, DMR_SYNC_MS_DATA);
    send_udp(b, sizeof b);
}

static void dmr_send_rpto(void)
{
    uint8_t b[64];
    char opt[48];
    int n;

    if (!cur.tg || cur.tg == 9990u)
        return;
    n = format(opt, sizeof opt, "TS2_1=%lu;", (unsigned long)cur.tg);
    memcpy(b, "RPTO", 4);
    put_be32(b + 4, dmr_hs_id);
    memcpy(b + 8, opt, (size_t)n);
    send_udp(b, 8 + n);
}

static void dmr_tune_tg(uint32_t tg, int unlink_first)
{
    if (unlink_first) {
        dmr_send_lc_pair(4000u, 0);     /* BrandMeister dynamic TG unlink (prevents multi-TG!) */
        vTaskDelay(pdMS_TO_TICKS(60));
    }
    if (tg && tg != 4000u && tg != 9990u) {
        dmr_send_rpto();
        dmr_send_lc_pair(tg, 0);
    }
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

/* ------------------------------------------------------------ Network TX packetizers (0W RF) */

static void tx_push_cb(int proto, const uint8_t *b, int n, int eot)
{
    if (txq_wr - txq_rd >= TXQ_N)
        return;
    struct tx_item *it = &txq[txq_wr & (TXQ_N - 1)];
    it->proto = (uint8_t)proto;
    it->n = (uint8_t)(n > 18 ? 18 : n);
    it->eot = (uint8_t)eot;
    if (b && it->n)
        memcpy(it->b, b, it->n);
    __asm__ volatile("" ::: "memory");
    txq_wr++;
    nwp_wake();
}

static void tx_dmr_header(int is_term)
{
    uint8_t b[55], full[12];
    int priv = (cur.tg == 9990u);
    uint32_t dst = cur.tg ? cur.tg : 208u;

    memset(b, 0, sizeof b);
    memcpy(b, "DMRD", 4);
    b[4] = (uint8_t)(tx_seq++ & 0xFFu);
    b[5] = (uint8_t)(my_dmr_id >> 16);
    b[6] = (uint8_t)(my_dmr_id >> 8);
    b[7] = (uint8_t)my_dmr_id;
    b[8] = (uint8_t)(dst >> 16);
    b[9] = (uint8_t)(dst >> 8);
    b[10] = (uint8_t)dst;
    put_be32(b + 11, dmr_hs_id);
    b[15] = (uint8_t)((priv ? 0xE0u : 0xA0u) | (is_term ? 2u : 1u));
    put_be32(b + 16, tx_sid);
    dmr_full_lc_make(tx_dmr_lc, is_term ? DMR_MASK_TERMINATOR_LC : DMR_MASK_VOICE_LC_HEADER, full);
    dmr_burst_data(b + 20, full, 1, is_term ? DMR_DT_TERMINATOR_LC : DMR_DT_VOICE_LC_HEADER,
                   DMR_SYNC_MS_DATA);
    send_udp(b, sizeof b);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void tx_dmr_voice_burst(void)
{
    uint8_t b[55], ambe[3][DMR_AMBE_BYTES];
    int priv = (cur.tg == 9990u);
    uint32_t dst = cur.tg ? cur.tg : 208u;

    for (int k = 0; k < 3; k++)
        memcpy(ambe[k], tx_batch[k], DMR_AMBE_BYTES);
    memset(b, 0, sizeof b);
    memcpy(b, "DMRD", 4);
    b[4] = (uint8_t)(tx_seq++ & 0xFFu);
    b[5] = (uint8_t)(my_dmr_id >> 16);
    b[6] = (uint8_t)(my_dmr_id >> 8);
    b[7] = (uint8_t)my_dmr_id;
    b[8] = (uint8_t)(dst >> 16);
    b[9] = (uint8_t)(dst >> 8);
    b[10] = (uint8_t)dst;
    put_be32(b + 11, dmr_hs_id);
    /* Slot 2 (0x80) | priv (0x40) | Voice Sync (0x10 on burst A) | seq 0..5 */
    b[15] = (uint8_t)(0x80u | (priv ? 0x40u : 0u) | (tx_dmr_pos == 0 ? 0x10u : 0u) | (uint8_t)tx_dmr_pos);
    put_be32(b + 16, tx_sid);
    if (tx_dmr_pos == 0) {
        dmr_burst_voice_sync(b + 20, ambe, DMR_SYNC_MS_VOICE);
    } else if (tx_dmr_pos <= 4) {
        static const uint8_t lcss[4] = { DMR_LCSS_FIRST, DMR_LCSS_CONT, DMR_LCSS_CONT, DMR_LCSS_LAST };
        dmr_burst_voice_emb(b + 20, ambe, 1, 0, lcss[tx_dmr_pos - 1], tx_dmr_emb[tx_dmr_pos - 1]);
    } else {
        static const uint8_t z4[4] = { 0, 0, 0, 0 };
        dmr_burst_voice_emb(b + 20, ambe, 1, 0, DMR_LCSS_SINGLE, z4);
    }
    tx_dmr_pos = (tx_dmr_pos + 1) % 6;
    send_udp(b, sizeof b);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void pack_dibits120(const uint8_t dib[YSF_FRAME_DIBITS], uint8_t out[120])
{
    for (int i = 0; i < 120; i++)
        out[i] = (uint8_t)((dib[i * 4] << 6) | (dib[i * 4 + 1] << 4) |
                           (dib[i * 4 + 2] << 2) | dib[i * 4 + 3]);
}

static void tx_ysf_send(int fi, int eot)
{
    uint8_t b[155], dch[10], voice[5][9];
    ysf_fich_t f;

    memset(&f, 0, sizeof f);
    f.fi = (uint8_t)fi;
    f.cs = 2; f.cm = 0; f.ft = 6; f.fn = tx_ysf_fn; f.dt = YSF_DT_VD2;
    if (fi == YSF_FI_CC) {
        for (int k = 0; k < 5; k++)
            memcpy(voice[k], tx_batch[k], 9);
        ysf_vd2_dch(tx_ysf_fn, "ALL", my_call, YSF_RADIO_ID, dch);
        ysf_tx_vd2(&f, dch, voice, tx_ysf_dib);
        tx_ysf_fn = (uint8_t)((tx_ysf_fn + 1) % 7);
    } else {
        f.fn = 0;
        ysf_tx_hc_tc(&f, fi, "ALL", my_call, tx_ysf_dib);
    }
    memcpy(b, "YSFD", 4);
    pad_space(b + 4, my_call, 10);
    pad_space(b + 14, my_call, 10);
    pad_space(b + 24, "ALL", 10);
    b[34] = (uint8_t)(((tx_seq++ & 0x7Fu) << 1) | (eot ? 1u : 0u));
    pack_dibits120(tx_ysf_dib, b + 35);
    send_udp(b, sizeof b);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void tx_m17_send(int eot)
{
    uint8_t b[54];
    char dst[12];
    uint16_t fn = (uint16_t)((tx_seq++ & 0x7FFFu) | (eot ? 0x8000u : 0u));

    memset(b, 0, sizeof b);
    memcpy(b, "M17 ", 4);
    b[4] = (uint8_t)(tx_sid >> 8);
    b[5] = (uint8_t)tx_sid;
    format(dst, sizeof dst, "%s", "@ALL");
    m17_encode_call(dst, b + 6);
    m17_encode_call(my_call, b + 12);
    b[18] = 0x00; b[19] = 0x05;         /* stream, Codec 2 3200 voice */
    b[34] = (uint8_t)(fn >> 8);
    b[35] = (uint8_t)fn;
    memcpy(b + 36, tx_batch[0], 8);
    memcpy(b + 44, tx_batch[1], 8);
    send_udp(b, sizeof b);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void tx_dcs_send(const uint8_t ambe[9], int eot)
{
    uint8_t b[100];
    char rname[9];
    uint8_t s = (uint8_t)(tx_seq % 21u);

    memset(b, 0, sizeof b);
    memcpy(b, "0001", 4);
    refl_base6(rname);
    rname[7] = (char)(cur.module ? cur.module : 'C');
    memcpy(b + 7, rname, 8);            /* RPT2 */
    rname[7] = 'G';
    memcpy(b + 15, rname, 8);           /* RPT1 */
    pad_space(b + 23, "CQCQCQ", 8);
    pad_space(b + 31, my_call, 8);
    pad_space(b + 39, "O705", 4);
    b[43] = (uint8_t)(tx_sid & 0xFFu);
    b[44] = (uint8_t)(tx_sid >> 8);
    b[45] = (uint8_t)(s | (eot ? 0x40u : 0u));
    if (ambe)
        memcpy(b + 46, ambe, 9);
    b[55] = 0x55; b[56] = 0x2D; b[57] = 0x16;
    b[58] = (uint8_t)(tx_seq & 0xFFu);
    b[59] = (uint8_t)(tx_seq >> 8);
    tx_seq++;
    send_udp(b, sizeof b);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void tx_ref_header(void)
{
    uint8_t b[58];
    char rname[9];

    memset(b, 0, sizeof b);
    b[0] = 0x3A; b[1] = 0x80;
    memcpy(b + 2, "DSVT", 4);
    b[6] = 0x10; b[10] = 0x20;
    b[14] = (uint8_t)(tx_sid >> 8);
    b[15] = (uint8_t)tx_sid;
    b[16] = 0x80;
    refl_base6(rname);
    rname[7] = (char)(cur.module ? cur.module : 'C');
    memcpy(b + 20, rname, 8);
    rname[7] = 'G';
    memcpy(b + 28, rname, 8);
    pad_space(b + 36, "CQCQCQ", 8);
    pad_space(b + 44, my_call, 8);
    pad_space(b + 52, "O705", 4);
    send_udp(b, sizeof b);
}

static void tx_ref_send(const uint8_t ambe[9], int eot)
{
    uint8_t b[29];
    uint8_t s = (uint8_t)(tx_seq++ % 21u);

    memset(b, 0, sizeof b);
    b[0] = 0x1D; b[1] = 0x80;
    memcpy(b + 2, "DSVT", 4);
    b[6] = 0x20; b[10] = 0x20;
    b[14] = (uint8_t)(tx_sid >> 8);
    b[15] = (uint8_t)tx_sid;
    b[16] = (uint8_t)(s | (eot ? 0x40u : 0u));
    if (ambe)
        memcpy(b + 17, ambe, 9);
    b[26] = 0x55; b[27] = 0x2D; b[28] = 0x16;
    send_udp(b, sizeof b);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void tx_p25_send(const uint8_t f18[18], int eot)
{
    if (eot) {
        uint8_t tdu[17];
        memset(tdu, 0, sizeof tdu);
        tdu[0] = 0x80;
        send_udp(tdu, sizeof tdu);
        return;
    }
    /* Pack first 11 bytes (simplified IMBE record for P25Gateway) */
    static const uint8_t rec_id[18] = {
        0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A,
        0x6B, 0x6C, 0x6D, 0x6E, 0x6F, 0x70, 0x71, 0x72, 0x73
    };
    uint8_t b[22];
    uint8_t rid = rec_id[tx_p25_rec];
    int off = (rid == 0x62 || rid == 0x6B) ? 10 : (rid == 0x63 || rid == 0x6C) ? 1 :
              (rid == 0x6A || rid == 0x73) ? 4 : 5;
    int len = (rid == 0x62 || rid == 0x6B) ? 22 : (rid == 0x63 || rid == 0x6C) ? 14 :
              (rid == 0x6A || rid == 0x73) ? 16 : 17;

    memset(b, 0, sizeof b);
    b[0] = rid;
    if (rid == 0x64) {
        uint32_t tg = cur.tg ? cur.tg : 10200u;
        b[1] = 0x00;
        b[2] = (uint8_t)(tg >> 16); b[3] = (uint8_t)(tg >> 8); b[4] = (uint8_t)tg;
    } else if (rid == 0x65) {
        b[1] = (uint8_t)(my_dmr_id >> 16); b[2] = (uint8_t)(my_dmr_id >> 8); b[3] = (uint8_t)my_dmr_id;
    }
    if (f18)
        memcpy(b + off, f18, 11);
    tx_p25_rec = (uint8_t)((tx_p25_rec + 1) % 18);
    send_udp(b, len);
    taskENTER_CRITICAL();
    st.tx_pkts++;
    taskEXIT_CRITICAL();
}

static void tx_begin_proto(void)
{
    tx_active = 1;
    tx_t0 = now_ms();
    tx_sid = tx_t0 ^ 0xA55A1357u;
    tx_seq = 0;
    tx_batch_n = 0;
    tx_dmr_pos = 0;
    tx_ysf_fn = 0;
    tx_p25_rec = 0;
    txq_rd = txq_wr;
    call_end();

    if (cur.proto == DVGW_DMR) {
        uint32_t dst = cur.tg ? cur.tg : 208u;
        dmr_lc_make(tx_dmr_lc, cur.tg == 9990u ? DMR_FLCO_UNIT : DMR_FLCO_GROUP, 0, dst, my_dmr_id);
        dmr_emb_lc_make(tx_dmr_lc, tx_dmr_emb);
        tx_dmr_header(0);
    } else if (cur.proto == DVGW_YSF) {
        tx_ysf_send(YSF_FI_HC, 0);
    } else if (cur.proto == DVGW_REF) {
        tx_ref_header();
    }

    int dstar_codec = (cur.proto == DVGW_DCS || cur.proto == DVGW_REF);
    voc_net_tx_set_cb(tx_push_cb);
    voc_net_tx_start(cur.proto, dstar_codec);

    taskENTER_CRITICAL();
    st.tx_on = 1;
    st.tx_start_ms = tx_t0;
    format(st.msg, sizeof st.msg, "TX NET (0W RF)");
    st.seq++;
    taskEXIT_CRITICAL();
}

static void tx_finish_proto(void)
{
    if (!tx_active)
        return;
    voc_net_tx_stop();
    if (sock >= 0) {
        switch (cur.proto) {
        case DVGW_DMR: tx_dmr_header(1); break;
        case DVGW_YSF: tx_ysf_send(YSF_FI_TC, 1); break;
        case DVGW_M17:
            if (tx_batch_n == 1)
                memset(tx_batch[1], 0, 8);
            tx_m17_send(1);
            break;
        case DVGW_DCS: tx_dcs_send(0, 1); break;
        case DVGW_REF: tx_ref_send(0, 1); break;
        case DVGW_P25: tx_p25_send(0, 1); break;
        }
    }
    tx_active = 0;
    tx_want = 0;
    taskENTER_CRITICAL();
    st.tx_on = 0;
    format(st.msg, sizeof st.msg, "Connecte (%s)", dvgw_proto_name(cur.proto));
    st.seq++;
    taskEXIT_CRITICAL();
}

static int tx_drain_queue(void)
{
    int sent = 0;

    while (txq_rd != txq_wr) {
        struct tx_item it = txq[txq_rd & (TXQ_N - 1)];
        __asm__ volatile("" ::: "memory");
        txq_rd++;
        if (!tx_active || sock < 0)
            continue;
        if (it.eot) {
            tx_finish_proto();
            return 1;
        }
        sent = 1;
        switch (cur.proto) {
        case DVGW_DMR:
            memcpy(tx_batch[tx_batch_n++], it.b, 9);
            if (tx_batch_n >= 3) {
                tx_dmr_voice_burst();
                tx_batch_n = 0;
            }
            break;
        case DVGW_YSF:
            memcpy(tx_batch[tx_batch_n++], it.b, 9);
            if (tx_batch_n >= 5) {
                tx_ysf_send(YSF_FI_CC, 0);
                tx_batch_n = 0;
            }
            break;
        case DVGW_M17:
            memcpy(tx_batch[tx_batch_n++], it.b, 8);
            if (tx_batch_n >= 2) {
                tx_m17_send(0);
                tx_batch_n = 0;
            }
            break;
        case DVGW_DCS:
            tx_dcs_send(it.b, 0);
            break;
        case DVGW_REF:
            tx_ref_send(it.b, 0);
            break;
        case DVGW_P25:
            tx_p25_send(it.b, 0);
            break;
        }
    }
    return sent;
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
    if (n >= 54 && !memcmp(p, "M17 ", 4) && !tx_active) {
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
        memcpy(f, p + 36, 8); f[8] = 1; voc_feed_frame(4, f, 9);
        memcpy(f, p + 44, 8); f[8] = 1; voc_feed_frame(4, f, 9);
        taskENTER_CRITICAL(); st.rx_frames += 2; taskEXIT_CRITICAL();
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
    if (n == 22) {
        dcs_send_keepalive();
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (D-STAR)");
        return;
    }
    if (n >= 55 && !memcmp(p, "0001", 4) && !tx_active) {
        uint16_t sid = (uint16_t)(p[43] | ((uint16_t)p[44] << 8));
        uint8_t seq = p[45];
        char my1[12], ur[12], rpt1[12], rpt2[12];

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
        voc_feed_frame(2, p + 46, 9);
        taskENTER_CRITICAL(); st.rx_frames++; taskEXIT_CRITICAL();
        if (seq & 0x40u)
            call_end();
    }
}

static void handle_ref(const uint8_t *p, int n)
{
    if (n == 5 && p[0] == 0x05 && p[2] == 0x18) {
        if (ref_stage == 0) {
            ref_send_login();
            ref_stage = 1;
            set_msg("Login REF DPlus...");
        }
        return;
    }
    if (n == 8 && p[0] == 0x08 && p[1] == 0xC0) {
        ref_stage = 2;
        set_state(DVGW_CONNECTED, "Connecte (REF)");
        return;
    }
    if (n == 3 && p[0] == 0x03 && p[1] == 0x60) {
        ref_send_ka();
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (REF)");
        return;
    }
    if (tx_active)
        return;
    if (n == 58 && p[0] == 0x3A && p[1] == 0x80) {
        uint16_t sid = (uint16_t)((p[14] << 8) | p[15]);
        char my1[12], ur[12], rpt1[12], rpt2[12];
        trim_copy(rpt2, sizeof rpt2, p + 20, 8);
        trim_copy(rpt1, sizeof rpt1, p + 28, 8);
        trim_copy(ur, sizeof ur, p + 36, 8);
        trim_copy(my1, sizeof my1, p + 44, 8);
        ref_stream = sid;
        call_begin(CALL_DSTAR, my1[0] ? my1 : "REF", ur[0] ? ur : cur.name, 0, 0);
        call_post_text(CALL_DSTAR, CALL_T_SRC, my1);
        call_post_text(CALL_DSTAR, CALL_T_DST, ur);
        return;
    }
    if (n >= 26 && p[0] == 0x1D && p[1] == 0x80) {
        uint16_t sid = (uint16_t)((p[14] << 8) | p[15]);
        uint8_t seq = p[16];
        if (!call_active || sid != ref_stream) {
            ref_stream = sid;
            call_begin(CALL_DSTAR, "REF", cur.name, 0, 0);
        } else {
            call_last_ms = now_ms();
        }
        voc_feed_frame(2, p + 17, 9);
        taskENTER_CRITICAL(); st.rx_frames++; taskEXIT_CRITICAL();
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
    if (n >= 155 && !memcmp(p, "YSFD", 4) && !tx_active) {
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
        taskENTER_CRITICAL(); st.rx_frames += 5; taskEXIT_CRITICAL();
        if (eot)
            call_end();
    }
}

static void handle_p25(const uint8_t *p, int n)
{
    if (n >= 1 && p[0] == 0xF0) {
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (P25)");
        return;
    }
    if (tx_active || n < 1)
        return;
    uint8_t rid = p[0];
    if (rid == 0x80) {
        call_end();
        return;
    }
    if (rid >= 0x62 && rid <= 0x73) {
        int off = (rid == 0x62 || rid == 0x6B) ? 10 : (rid == 0x63 || rid == 0x6C) ? 1 :
                  (rid == 0x6A || rid == 0x73) ? 4 : 5;
        if (n < off + 11)
            return;
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (P25)");
        if (rid == 0x65) {
            uint32_t src = ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
            char ts[24], td[24];
            format(ts, sizeof ts, "%lu", (unsigned long)src);
            format(td, sizeof td, "TG %lu", (unsigned long)(cur.tg ? cur.tg : 10200u));
            if (!call_active || src != st.src_id) {
                call_begin(CALL_P25, ts, td, src, 0);
                call_post_ids(CALL_P25, CALL_GROUP, src, cur.tg, 0, 0);
            }
        } else if (!call_active) {
            call_begin(CALL_P25, "P25", cur.name, 0, 0);
        } else {
            call_last_ms = now_ms();
        }
        voc_feed_p25_u88(p + off);
        taskENTER_CRITICAL(); st.rx_frames++; taskEXIT_CRITICAL();
    }
}

static void handle_nxdn(const uint8_t *p, int n)
{
    if (n >= 5 && !memcmp(p, "NXDNP", 5)) {
        if (st.state != DVGW_CONNECTED)
            set_state(DVGW_CONNECTED, "Connecte (NXDN)");
        return;
    }
    if (n >= 43 && !memcmp(p, "NXDND", 5) && !tx_active) {
        uint16_t src = (uint16_t)((p[5] << 8) | p[6]);
        uint16_t dst = (uint16_t)((p[7] << 8) | p[8]);
        uint8_t fl = p[9];
        if (fl & 0x08u) {               /* trailer */
            call_end();
            return;
        }
        if (!(fl & 0x04u)) {            /* voice */
            char ts[24], td[24];
            format(ts, sizeof ts, "%u", (unsigned)src);
            format(td, sizeof td, "TG %u", (unsigned)dst);
            if (!call_active || (uint32_t)src != st.src_id) {
                call_begin(CALL_NXDN48, ts, td, src, 0);
                call_post_ids(CALL_NXDN48, CALL_GROUP, src, dst, 0, 0);
            } else {
                call_last_ms = now_ms();
            }
            voc_feed_nxdn_frame(p + 10);
            taskENTER_CRITICAL(); st.rx_frames += 4; taskEXIT_CRITICAL();
        }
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
            dmr_tune_tg(cur.tg, 1);     /* unlink stale dynamic TGs (4000) then open cur.tg */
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
    if (n >= 55 && !memcmp(p, "DMRD", 4) && !tx_active) {
        uint32_t src = ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
        uint32_t dst = ((uint32_t)p[8] << 16) | ((uint32_t)p[9] << 8) | p[10];
        uint8_t fl = p[15];
        int ts = (fl & 0x80u) ? 2 : 1;
        int priv = (fl & 0x40u) ? 1 : 0;
        int ftype = (fl >> 4) & 3;
        int dtype = fl & 0x0Fu;
        uint32_t sid = ((uint32_t)p[16] << 24) | ((uint32_t)p[17] << 16) |
                       ((uint32_t)p[18] << 8) | p[19];

        /* Strict TG filter: when a TG is selected, ignore other group TGs (allow private/Parrot) */
        if (cur.tg > 0 && !priv && dst != cur.tg)
            return;

        if (ftype == 2 && dtype == 2) {
            if (call_active && sid == dmr_stream)
                call_end();
            return;
        }
        if (ftype != 2) {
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
            taskENTER_CRITICAL(); st.rx_frames += 3; taskEXIT_CRITICAL();
        }
    }
}

/* ------------------------------------------------------------ socket lifecycle */

static void close_socket(int send_bye)
{
    if (tx_active)
        tx_finish_proto();
    if (sock >= 0) {
        if (send_bye) {
            switch (cur.proto) {
            case DVGW_M17:  m17_send_disc(); break;
            case DVGW_DCS:  dcs_send_disc(); break;
            case DVGW_REF:  ref_send_disc(); break;
            case DVGW_YSF:  ysf_send_unlink(); break;
            case DVGW_DMR:  dmr_send_close(); break;
            case DVGW_P25:  p25_send_unlink(); break;
            case DVGW_NXDN: nxdn_send_unlink(); break;
            }
        }
        sl_Close((_i16)sock);
        sock = -1;
    }
    call_end();
    if (!radio_rf_isolated) {
        voc_set_rf_mute(0);
        if (saved_mode >= 0 && radio.mode != saved_mode) {
            radio_request(radio.hz, saved_mode);
            saved_mode = -1;
        }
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

    int want_mode = radio_mode_for_proto(cur.proto);
    if (saved_mode < 0 && !RADIO_MODE_DV(radio.mode))
        saved_mode = radio.mode;
    voc_set_rf_mute(1);
    if (radio.mode != want_mode)
        radio_request(radio.hz ? radio.hz : 433450000u, want_mode);

    dmr_stage = 0;
    ref_stage = 0;
    m17_stream = dcs_stream = ref_stream = 0;
    dmr_stream = 0;
    ka_at = now_ms();
    retry_at = 0;
    set_state(DVGW_CONNECTING, "Connexion...");

    switch (cur.proto) {
    case DVGW_M17:  m17_send_conn(); break;
    case DVGW_DCS:  dcs_send_conn(); break;
    case DVGW_REF:  ref_send_conn(); break;
    case DVGW_YSF:  ysf_send_poll(); break;
    case DVGW_DMR:  dmr_send_rptl(); break;
    case DVGW_P25:  p25_send_poll(); break;
    case DVGW_NXDN: nxdn_send_poll(); break;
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
        st.tx_on = 0;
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
            st.tx_on = 0;
            st.talker[0] = 0;
            st.target[0] = 0;
            st.rx_pkts = 0;
            st.rx_frames = 0;
            st.tx_pkts = 0;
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

    /* Live DMR TG retune (unlink TG 4000 first to avoid multi-TG overlap!) */
    if (req_tg_flag) {
        uint32_t new_tg = req_tg;
        req_tg_flag = 0;
        if (cur.proto == DVGW_DMR) {
            if (tx_active)
                tx_finish_proto();
            cur.tg = new_tg;
            call_end();
            taskENTER_CRITICAL();
            st.tg = new_tg;
            st.talker[0] = 0;
            st.target[0] = 0;
            st.src_id = 0;
            if (new_tg == 9990u)
                format(st.msg, sizeof st.msg, "Parrot 9990 (PTT = test)");
            else if (new_tg)
                format(st.msg, sizeof st.msg, "TG %lu ouvert", (unsigned long)new_tg);
            else
                format(st.msg, sizeof st.msg, "Tous TG actifs");
            st.seq++;
            taskEXIT_CRITICAL();
            if (sock >= 0 && dmr_stage == 3) {
                dmr_tune_tg(new_tg, 1);
                busy = 1;
            }
        }
    }

    /* Live module retune for M17 / DCS / REF */
    if (req_mod_flag) {
        char m = req_mod;
        req_mod_flag = 0;
        if ((cur.proto == DVGW_M17 || cur.proto == DVGW_DCS || cur.proto == DVGW_REF) &&
            m >= 'A' && m <= 'Z' && m != cur.module) {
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

    /* Network TX start / TOT / stop */
    if (tx_want && !tx_active && st.state == DVGW_CONNECTED && cur.proto != DVGW_NXDN) {
        tx_begin_proto();
        busy = 1;
    } else if (tx_active && (!tx_want || now_ms() - tx_t0 >= TX_TOT_MS)) {
        voc_net_tx_stop();              /* voc_task sends EOT item -> tx_finish_proto */
        if (now_ms() - tx_t0 >= TX_TOT_MS)
            tx_finish_proto();
    }
    if (tx_drain_queue())
        busy = 1;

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
        case DVGW_REF:
            if (ref_stage == 0)
                ref_send_conn();
            else if (ref_stage == 1)
                ref_send_login();
            else
                ref_send_ka();
            break;
        case DVGW_YSF:
            ysf_send_poll();
            break;
        case DVGW_P25:
            p25_send_poll();
            break;
        case DVGW_NXDN:
            nxdn_send_poll();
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

    /* Drain incoming UDP packets */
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
        case DVGW_M17:  handle_m17(pkt, r); break;
        case DVGW_DCS:  handle_dcs(pkt, r); break;
        case DVGW_REF:  handle_ref(pkt, r); break;
        case DVGW_YSF:  handle_ysf(pkt, r); break;
        case DVGW_DMR:  handle_dmr(pkt, r); break;
        case DVGW_P25:  handle_p25(pkt, r); break;
        case DVGW_NXDN: handle_nxdn(pkt, r); break;
        }
    }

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
    if (tx_active)
        tx_finish_proto();
    if (sock >= 0) {
        sl_Close((_i16)sock);
        sock = -1;
    }
    call_end();
    if (!radio_rf_isolated)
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

int dvgw_group_of(int proto)
{
    switch (proto) {
    case DVGW_DMR:  return DVGW_GRP_DMR;
    case DVGW_YSF:  return DVGW_GRP_YSF;
    case DVGW_DCS:
    case DVGW_REF:  return DVGW_GRP_DSTAR;
    case DVGW_M17:  return DVGW_GRP_M17;
    case DVGW_P25:  return DVGW_GRP_P25;
    case DVGW_NXDN: return DVGW_GRP_NXDN;
    default:        return DVGW_GRP_DMR;
    }
}

const char *dvgw_proto_name(int proto)
{
    switch (proto) {
    case DVGW_M17:  return "M17";
    case DVGW_YSF:  return "YSF";
    case DVGW_DCS:  return "D-STAR";
    case DVGW_REF:  return "REF";
    case DVGW_DMR:  return "DMR";
    case DVGW_P25:  return "P25";
    case DVGW_NXDN: return "NXDN";
    default:        return "?";
    }
}

const char *dvgw_group_name(int grp)
{
    switch (grp) {
    case DVGW_GRP_DMR:   return "DMR";
    case DVGW_GRP_YSF:   return "YSF";
    case DVGW_GRP_DSTAR: return "D-STAR";
    case DVGW_GRP_M17:   return "M17";
    case DVGW_GRP_P25:   return "P25";
    case DVGW_GRP_NXDN:  return "NXDN";
    default:             return "?";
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

void dvgw_enter_mode(void)
{
    if (saved_mode < 0 && !radio_rf_isolated && !RADIO_MODE_DV(radio.mode))
        saved_mode = radio.mode;
    radio_rf_isolated = 1;
    voc_set_rf_mute(1);
    call_rx_clear();
    if (!RADIO_MODE_DV(radio.mode))
        radio_request(radio.hz ? radio.hz : 433450000u, RADIO_DMR);
}

void dvgw_exit_mode(void)
{
    int restore = saved_mode;

    saved_mode = -1;
    radio_rf_isolated = 0;
    dvgw_tx_set(0);
    dvgw_disconnect();
    voc_set_rf_mute(0);
    call_rx_clear();
    if (restore >= 0 && radio.mode != restore)
        radio_request(radio.hz, restore);
}

int dvgw_connect(int idx)
{
    ensure_defaults();
    if (idx < 0 || idx >= n_entries)
        return -1;
    tx_want = 0;
    req_stop = 0;
    req_idx = idx;
    req_connect = 1;
    nwp_wake();
    return 0;
}

void dvgw_disconnect(void)
{
    tx_want = 0;
    req_connect = 0;
    req_tg_flag = 0;
    req_mod_flag = 0;
    req_stop = 1;
    nwp_wake();
}

int dvgw_set_tg(uint32_t tg)
{
    ensure_defaults();
    if (tg > 16777215u)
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

void dvgw_tx_set(int on)
{
    tx_want = on ? 1 : 0;
    nwp_wake();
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
    if (same_text(s, "REF") || same_text(s, "DPLUS"))
        return DVGW_REF;
    if (same_text(s, "DMR"))
        return DVGW_DMR;
    if (same_text(s, "P25"))
        return DVGW_P25;
    if (same_text(s, "NXDN"))
        return DVGW_NXDN;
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

#define FILE_BUF_SZ 12288

static void save_file(void)
{
    static char buf[FILE_BUF_SZ] __attribute__((aligned(4)));
    int n = 0;

    if (!ic705_dir && card_open())
        return;
    n += format(buf + n, sizeof buf - n,
                "# Open705 MMDVM/Pi-Star presets: PROTO,NAME,HOST,PORT,MOD_OR_TG,PASS\r\n");
    for (int i = 0; i < n_entries && n < (int)sizeof buf - 128; i++) {
        struct dvgw_entry e = entries[i];
        const char *pn = e.proto == DVGW_M17 ? "M17" : e.proto == DVGW_YSF ? "YSF" :
                         e.proto == DVGW_DCS ? "DCS" : e.proto == DVGW_REF ? "REF" :
                         e.proto == DVGW_P25 ? "P25" : e.proto == DVGW_NXDN ? "NXDN" : "DMR";
        if (e.proto == DVGW_DMR)
            n += format(buf + n, sizeof buf - n, "%s,%s,%s,%u,%lu,%s\r\n",
                        pn, e.name, e.host, (unsigned)e.port, (unsigned long)e.tg, e.pass);
        else if (e.proto == DVGW_P25 || e.proto == DVGW_NXDN)
            n += format(buf + n, sizeof buf - n, "%s,%s,%s,%u,%lu,\r\n",
                        pn, e.name, e.host, (unsigned)e.port, (unsigned long)e.tg);
        else if (e.proto == DVGW_M17 || e.proto == DVGW_DCS || e.proto == DVGW_REF)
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
    static char buf[FILE_BUF_SZ];
    static struct dvgw_entry parsed[DVGW_MAX];
    uint32_t cl, sz;
    int r;

    ensure_defaults();
    if (!ic705_dir && card_open())
        return;
    r = fat_find_in(ic705_dir, DVGW_FILE, 0, &cl, &sz);
    if (r == E_NOFILE) {
        save_file();
        return;
    }
    if (r || sz == 0 || sz >= sizeof buf)
        return;
    if (fat_load(cl, sz, (uint8_t *)buf, sizeof buf - 1))
        return;
    buf[sz] = 0;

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
        if (pr == DVGW_DMR || pr == DVGW_P25 || pr == DVGW_NXDN) {
            int ok2 = 1;
            e.tg = (f_arg && f_arg[0]) ? parse_number(f_arg, 10, &ok2) : 0;
            if (!ok2)
                e.tg = 0;
            if (pr == DVGW_DMR && f_pass)
                format(e.pass, sizeof e.pass, "%s", f_pass);
        } else if (pr == DVGW_M17 || pr == DVGW_DCS || pr == DVGW_REF) {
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
