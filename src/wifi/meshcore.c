/* MeshCore Companion Wi-Fi Client (meshcore.h).
 *
 * Pure integer C (zero VFP/NEON in wifi_task). Speaks the official MeshCore
 * Companion Radio Protocol v3+ over TCP (default port 5000):
 *   Client -> Radio: '<' (0x3C), uint16 LE length, payload
 *   Radio -> Client: '>' (0x3E), uint16 LE length, payload
 *
 * Supports multi-channel RX/TX (0..15), #hashtag (SHA-256) & private channels,
 * official 0-hop nearby discovery (CMD_SEND_CONTROL_DATA 0x80 -> PUSH 0x8E),
 * Heltec V3 battery/storage telemetry, and SD persistence (\IC-705\MESHCORE.CFG
 * + \IC-705\MCLOG.TXT for the last 20 messages). */
#define LOG_TAG "meshcore"
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "meshcore.h"
#include <ti/drivers/net/wifi/simplelink.h>

#define MC_CFG_FILE   "MESHCORE.CFG"
#define MC_LOG_FILE   "MCLOG.TXT"
#define MC_FILE_DATE  0x5B87
#define MC_RETRY_MS   5000u
#define MC_SYNC_MS    20000u
#define MC_RX_WD_MS   45000u

/* Official MeshCore Companion Protocol v3+ codes (MyMesh.cpp) */
#define CMD_APP_START                 1
#define CMD_SEND_CHANNEL_TXT_MSG      3
#define CMD_GET_CONTACTS              4
#define CMD_SEND_SELF_ADVERT          7
#define CMD_SYNC_NEXT_MESSAGE         10
#define CMD_GET_BATT_AND_STORAGE      20
#define CMD_DEVICE_QUERY              22
#define CMD_GET_CHANNEL               31
#define CMD_SET_CHANNEL               32
#define CMD_SEND_CONTROL_DATA         55

#define CTL_TYPE_NODE_DISCOVER_REQ    0x80
#define CTL_TYPE_NODE_DISCOVER_RESP   0x90

#define RESP_CODE_OK                  0
#define RESP_CODE_ERR                 1
#define RESP_CODE_CONTACTS_START      2
#define RESP_CODE_CONTACT             3
#define RESP_CODE_END_OF_CONTACTS     4
#define RESP_CODE_SELF_INFO           5
#define RESP_CODE_SENT                6
#define RESP_CODE_CONTACT_MSG_RECV    7
#define RESP_CODE_CHANNEL_MSG_RECV    8
#define RESP_CODE_NO_MORE_MESSAGES    10
#define RESP_CODE_BATT_AND_STORAGE    12
#define RESP_CODE_DEVICE_INFO         13
#define RESP_CODE_CONTACT_MSG_RECV_V3 16
#define RESP_CODE_CHANNEL_MSG_RECV_V3 17
#define RESP_CODE_CHANNEL_INFO        18

#define PUSH_CODE_ADVERT              0x80
#define PUSH_CODE_MSG_WAITING         0x83
#define PUSH_CODE_NEW_ADVERT          0x8A
#define PUSH_CODE_CONTROL_DATA        0x8E

static struct mc_status  st = { .host = "192.168.1.38", .port = 5000 };
static struct mc_channel channels[MC_MAX_CHANNELS] = {
    { 0, 1, "Public", { 0 } },
};
static struct mc_contact contacts[MC_MAX_CONTACTS];
static int               contact_n;
static struct mc_nearby  nearby[MC_MAX_NEARBY];
static int               nearby_n;
static struct mc_msg     msgs[MC_MAX_MSGS];
static int               msg_n;
static volatile uint32_t seq_no;

/* Cross-task flags */
static volatile int want_on;
static volatile int req_reconnect;
static volatile int req_sync;
static volatile int req_discover;
static volatile int req_advert;
static volatile int file_loaded;
static volatile int file_save_req;
static volatile int log_loaded;
static volatile int log_save_req;
static volatile int in_self_test;

/* Outbound message slot (GUI / console -> wifi_task) */
static volatile int tx_pending;
static uint8_t      tx_ch;
static char         tx_text[MC_TEXT_MAX];

/* Outbound set-channel slot (GUI / console -> wifi_task) */
static volatile int set_ch_pending;
static uint8_t      set_ch_idx;
static char         set_ch_name[MC_NAME_MAX];
static uint8_t      set_ch_secret[16];

/* wifi_task private TCP & protocol state */
static int            sock = -1;
static int            sock_connecting;
static SlSockAddrIn_t conn_sa;
static int            got_self_info;
static int            app_start_retries;
static uint32_t       app_start_at;
static uint32_t       retry_at, last_sync_at, last_rx_at, discover_adv_at, discover_until;
static uint32_t discover_tag;
static uint32_t ch_fetch_at;
static int            ch_fetch_next = -1;     /* 0..15 while syncing channel table */
static int            contacts_after_ch;      /* send CMD_GET_CONTACTS once channels done */
static uint8_t  rx_buf[320];
static int      rx_state;               /* 0=wait '>', 1=len_lo, 2=len_hi, 3=payload */
static uint16_t rx_want, rx_got;
static uint8_t  tx_frame[200];
static int      want_next_msg;

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t rd_i32(const uint8_t *p)
{
    return (int32_t)rd_u32(p);
}

static void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

/* Compact single-block SHA-256 (<= 55 bytes) for #hashtag & private keys */
static const uint32_t mc_sha_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffaU, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t ror32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha256_short(const uint8_t *msg, unsigned len, uint8_t out[32])
{
    uint8_t blk[64];
    uint32_t w[64];
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    if (len > 55u) len = 55u;
    memset(blk, 0, sizeof blk);
    memcpy(blk, msg, len);
    blk[len] = 0x80u;
    uint32_t bits = len * 8u;
    blk[60] = (uint8_t)(bits >> 24);
    blk[61] = (uint8_t)(bits >> 16);
    blk[62] = (uint8_t)(bits >> 8);
    blk[63] = (uint8_t)(bits);

    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)blk[4 * i] << 24) | ((uint32_t)blk[4 * i + 1] << 16)
             | ((uint32_t)blk[4 * i + 2] << 8) | (uint32_t)blk[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = hh + S1 + ch + mc_sha_k[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    for (int i = 0; i < 8; i++) {
        out[4 * i]     = (uint8_t)(h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(h[i] >> 8);
        out[4 * i + 3] = (uint8_t)(h[i]);
    }
}

static int parse_ipv4(const char *s, uint32_t *out_ip)
{
    uint32_t ip = 0;
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9')
            return 0;
        unsigned v = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10u + (unsigned)(*s - '0');
            if (v > 255u)
                return 0;
            s++;
        }
        ip = (ip << 8) | v;
        if (i < 3) {
            if (*s != '.')
                return 0;
            s++;
        }
    }
    if (*s != 0)
        return 0;
    *out_ip = ip;
    return 1;
}

/* ------------------------------------------------------------ protocol send */

static int send_frame(const uint8_t *payload, int len)
{
    if (sock < 0 || sock_connecting || len <= 0 || len > (int)sizeof(tx_frame) - 3)
        return -1;
    tx_frame[0] = 0x3Cu;                /* '<' client -> radio */
    tx_frame[1] = (uint8_t)(len & 0xFF);
    tx_frame[2] = (uint8_t)((len >> 8) & 0xFF);
    memcpy(tx_frame + 3, payload, (size_t)len);
    int total = len + 3, off = 0, tries = 0;
    while (off < total) {
        _i16 r = sl_Send((_i16)sock, tx_frame + off, (_i16)(total - off), 0);
        if (r > 0) {
            off += r;
            tries = 0;
        } else if (r == SL_ERROR_BSD_EAGAIN && ++tries < 40) {
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            return -1;
        }
    }
    return 0;
}

static void send_device_query_and_start(void)
{
    uint8_t q[2] = { CMD_DEVICE_QUERY, 3 };
    send_frame(q, 2);

    uint8_t p[16];
    memset(p, 0, sizeof p);
    p[0] = CMD_APP_START;
    p[1] = 3;                           /* protocol v3+ (with SNR in msg frames) */
    memcpy(p + 8, "Open705", 7);
    send_frame(p, 15);
}

static void send_get_contacts(void)
{
    uint8_t p[1] = { CMD_GET_CONTACTS };
    send_frame(p, 1);
}

static void send_sync_next(void)
{
    uint8_t p[1] = { CMD_SYNC_NEXT_MESSAGE };
    send_frame(p, 1);
}

static void send_get_batt(void)
{
    uint8_t p[1] = { CMD_GET_BATT_AND_STORAGE };
    send_frame(p, 1);
}

static void send_get_channel(uint8_t idx)
{
    uint8_t p[2] = { CMD_GET_CHANNEL, idx };
    send_frame(p, 2);
}

static void send_node_discover_req(uint32_t tag)
{
    /* Official MeshCore 0-hop Node Discover Request (MyMesh.cpp):
     *   [CMD_SEND_CONTROL_DATA(55), CTL_TYPE_NODE_DISCOVER_REQ(0x80),
     *    filter(0x1E = CHAT|REPEATER|ROOM|SENSOR), tag(u32 LE), since=0(u32 LE)] */
    uint8_t p[11];
    p[0] = CMD_SEND_CONTROL_DATA;
    p[1] = CTL_TYPE_NODE_DISCOVER_REQ;
    p[2] = 0x1Eu;
    wr_u32(p + 3, tag);
    wr_u32(p + 7, 0u);
    send_frame(p, 11);
}

/* ------------------------------------------------------------ protocol decode */

static void copy_clean_str(char *dst, int dst_sz, const uint8_t *src, int src_len)
{
    int o = 0;
    for (int i = 0; i < src_len && o < dst_sz - 1 && src[i]; i++) {
        uint8_t c = src[i];
        if (c == '\r' || c == '\n' || c == '\t')
            dst[o++] = ' ';
        else if (c >= 32 && c < 127)
            dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static void find_contact_name(const uint8_t pub6[6], char out[MC_NAME_MAX])
{
    taskENTER_CRITICAL();
    for (int i = 0; i < contact_n; i++) {
        if (memcmp(contacts[i].pubkey, pub6, 6) == 0) {
            format(out, MC_NAME_MAX, "%s", contacts[i].name);
            taskEXIT_CRITICAL();
            return;
        }
    }
    taskEXIT_CRITICAL();
    format(out, MC_NAME_MAX, "%02X%02X%02X", pub6[0], pub6[1], pub6[2]);
}

static void upsert_contact(const uint8_t *p, int len)
{
    if (len < 132)
        return;
    struct mc_contact c;
    memset(&c, 0, sizeof c);
    memcpy(c.pubkey, p + 1, 6);
    c.type = p[33];
    c.path_len = p[35];
    copy_clean_str(c.name, sizeof c.name, p + 100, 32);
    if (!c.name[0])
        format(c.name, sizeof c.name, "%02X%02X%02X", c.pubkey[0], c.pubkey[1], c.pubkey[2]);
    if (len >= 144) {
        c.last_ts = rd_u32(p + 132);
        int32_t la = rd_i32(p + 136);
        int32_t lo = rd_i32(p + 140);
        if ((la != 0 || lo != 0) && la >= -90000000 && la <= 90000000 &&
            lo >= -180000000 && lo <= 180000000) {
            c.has_pos = 1;
            c.lat_e6 = la;
            c.lon_e6 = lo;
        }
    }

    taskENTER_CRITICAL();
    int found = -1;
    for (int i = 0; i < contact_n; i++) {
        if (memcmp(contacts[i].pubkey, c.pubkey, 6) == 0) {
            found = i;
            break;
        }
    }
    if (found >= 0) {
        contacts[found] = c;
    } else if (contact_n < MC_MAX_CONTACTS) {
        contacts[contact_n++] = c;
    } else {
        contacts[MC_MAX_CONTACTS - 1] = c;
    }
    /* Refresh matching nearby entry name if discovered before contacts arrived */
    for (int i = 0; i < nearby_n; i++) {
        if (memcmp(nearby[i].pubkey, c.pubkey, 6) == 0)
            format(nearby[i].name, sizeof nearby[i].name, "%s", c.name);
    }
    seq_no++;
    taskEXIT_CRITICAL();
}

static void upsert_nearby(const uint8_t pub6[6], uint8_t type, int8_t snr_in_x4,
                          int8_t snr_out_x4, int8_t rssi)
{
    struct mc_nearby nb;
    memset(&nb, 0, sizeof nb);
    memcpy(nb.pubkey, pub6, 6);
    nb.type = type ? type : MC_TYPE_REPEATER;
    nb.snr_in_x4 = snr_in_x4;
    nb.snr_out_x4 = snr_out_x4;
    nb.rssi = rssi;
    nb.tick_ms = now_ms();
    find_contact_name(pub6, nb.name);

    taskENTER_CRITICAL();
    int found = -1;
    for (int i = 0; i < nearby_n; i++) {
        if (memcmp(nearby[i].pubkey, pub6, 6) == 0) {
            found = i;
            break;
        }
    }
    if (found >= 0) {
        nearby[found] = nb;
    } else if (nearby_n < MC_MAX_NEARBY) {
        nearby[nearby_n++] = nb;
    } else {
        for (int i = MC_MAX_NEARBY - 1; i > 0; i--)
            nearby[i] = nearby[i - 1];
        nearby[0] = nb;
    }
    seq_no++;
    taskEXIT_CRITICAL();
}

static void push_msg(const struct mc_msg *m, int persist)
{
    taskENTER_CRITICAL();
    if (msg_n < MC_MAX_MSGS)
        msg_n++;
    for (int i = msg_n - 1; i > 0; i--)
        msgs[i] = msgs[i - 1];
    msgs[0] = *m;
    if (!m->is_tx)
        st.rx_msgs++;
    else
        st.tx_msgs++;
    seq_no++;
    taskEXIT_CRITICAL();
    if (persist && !in_self_test)
        log_save_req = 1;
}

static void handle_frame(const uint8_t *p, int len)
{
    if (len < 1)
        return;
    uint8_t code = p[0];
    st.rx_frames++;

    if (code == RESP_CODE_SELF_INFO && len >= 58) {
        int32_t la = rd_i32(p + 36);
        int32_t lo = rd_i32(p + 40);
        uint32_t freq = rd_u32(p + 48);
        /* MeshCore MyMesh.cpp sends freq in kHz (e.g. 869618); normalize to Hz */
        if (freq > 0 && freq < 10000000u)
            freq *= 1000u;
        got_self_info = 1;
        app_start_at = 0;
        taskENTER_CRITICAL();
        st.tx_dbm = p[2];
        st.freq_hz = freq;
        st.bw_hz = rd_u32(p + 52);
        st.sf = p[56];
        st.cr = p[57];
        if ((la != 0 || lo != 0) && la >= -90000000 && la <= 90000000) {
            st.self_has_pos = 1;
            st.self_lat_e6 = la;
            st.self_lon_e6 = lo;
        }
        copy_clean_str(st.self_name, sizeof st.self_name, p + 58, len - 58);
        format(st.info, sizeof st.info, "Connecte: %s (SF%u)",
               st.self_name[0] ? st.self_name : "MeshCore", (unsigned)st.sf);
        seq_no++;
        taskEXIT_CRITICAL();
        if (sock >= 0 && !sock_connecting) {
            send_get_batt();
            ch_fetch_next = 0;
            ch_fetch_at = now_ms() + 80u;
            contacts_after_ch = 1;
            want_next_msg = 1;
        }
        return;
    }

    if (code == RESP_CODE_CHANNEL_INFO && len >= 50) {
        uint8_t idx = p[1];
        if (idx < MC_MAX_CHANNELS) {
            struct mc_channel ch;
            memset(&ch, 0, sizeof ch);
            ch.idx = idx;
            copy_clean_str(ch.name, sizeof ch.name, p + 2, 32);
            memcpy(ch.secret, p + 34, 16);
            ch.active = (ch.name[0] != 0) ? 1 : 0;
            taskENTER_CRITICAL();
            channels[idx] = ch;
            seq_no++;
            taskEXIT_CRITICAL();
        }
        return;
    }

    if (code == RESP_CODE_BATT_AND_STORAGE && len >= 11) {
        taskENTER_CRITICAL();
        st.batt_mv = rd_u16(p + 1);
        st.storage_used_kb = rd_u32(p + 3);
        st.storage_total_kb = rd_u32(p + 7);
        seq_no++;
        taskEXIT_CRITICAL();
        return;
    }

    if (code == RESP_CODE_CONTACT || code == PUSH_CODE_NEW_ADVERT) {
        upsert_contact(p, len);
        return;
    }

    /* Official 0-hop Node Discover Response (MyMesh.cpp onControlDataRecv):
     *   p[0]=0x8E, p[1]=snr_in*4, p[2]=rssi, p[3]=path_len,
     *   p[4]=(0x90 | node_type), p[5]=snr_out*4, p[6..9]=tag, p[10..]=pubkey */
    if (code == PUSH_CODE_CONTROL_DATA && len >= 16) {
        if ((p[4] & 0xF0u) == CTL_TYPE_NODE_DISCOVER_RESP) {
            uint8_t ntype = p[4] & 0x0Fu;
            int8_t snr_in = (int8_t)p[1];
            int8_t rssi = (int8_t)p[2];
            int8_t snr_out = (int8_t)p[5];
            upsert_nearby(p + 10, ntype, snr_in, snr_out, rssi);
        }
        return;
    }

    if (code == PUSH_CODE_MSG_WAITING) {
        want_next_msg = 1;
        return;
    }

    if (code == RESP_CODE_NO_MORE_MESSAGES) {
        want_next_msg = 0;
        return;
    }

    if (code == RESP_CODE_CONTACT_MSG_RECV || code == RESP_CODE_CONTACT_MSG_RECV_V3) {
        int v3 = (code == RESP_CODE_CONTACT_MSG_RECV_V3);
        int off = v3 ? 4 : 1;
        if (len < off + 12)
            return;
        struct mc_msg m;
        memset(&m, 0, sizeof m);
        m.is_channel = 0;
        m.snr_x4 = v3 ? (int8_t)p[1] : 0;
        find_contact_name(p + off, m.sender);
        m.path_len = p[off + 6];
        uint8_t txt_type = p[off + 7];
        int toff = off + 12 + (txt_type == 2 ? 4 : 0);
        if (toff < len)
            copy_clean_str(m.text, sizeof m.text, p + toff, len - toff);
        m.tick_ms = now_ms();
        push_msg(&m, 1);
        want_next_msg = 1;
        return;
    }

    if (code == RESP_CODE_CHANNEL_MSG_RECV || code == RESP_CODE_CHANNEL_MSG_RECV_V3) {
        int v3 = (code == RESP_CODE_CHANNEL_MSG_RECV_V3);
        int off = v3 ? 4 : 1;
        if (len < off + 7)
            return;
        struct mc_msg m;
        memset(&m, 0, sizeof m);
        m.is_channel = 1;
        m.snr_x4 = v3 ? (int8_t)p[1] : 0;
        m.channel_idx = p[off];
        m.path_len = p[off + 1];
        char raw[MC_TEXT_MAX];
        copy_clean_str(raw, sizeof raw, p + off + 7, len - (off + 7));
        const char *colon = 0;
        for (int i = 0; raw[i] && i < MC_NAME_MAX - 1; i++) {
            if (raw[i] == ':' && raw[i + 1] == ' ') {
                colon = raw + i;
                break;
            }
        }
        if (colon) {
            int sl = (int)(colon - raw);
            if (sl > MC_NAME_MAX - 1) sl = MC_NAME_MAX - 1;
            memcpy(m.sender, raw, (size_t)sl);
            m.sender[sl] = 0;
            format(m.text, sizeof m.text, "%s", colon + 2);
        } else {
            meshcore_channel_name(m.channel_idx, m.sender, sizeof m.sender);
            format(m.text, sizeof m.text, "%s", raw);
        }
        m.tick_ms = now_ms();
        push_msg(&m, 1);
        want_next_msg = 1;
        return;
    }

    if (code == PUSH_CODE_ADVERT) {
        if (sock >= 0 && !sock_connecting)
            send_get_contacts();
    }
}

static void feed_bytes(const uint8_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        uint8_t b = buf[i];
        switch (rx_state) {
        case 0:
            if (b == 0x3Eu)
                rx_state = 1;
            break;
        case 1:
            rx_want = b;
            rx_state = 2;
            break;
        case 2:
            rx_want |= (uint16_t)b << 8;
            rx_got = 0;
            if (rx_want == 0 || rx_want > sizeof rx_buf)
                rx_state = 0;
            else
                rx_state = 3;
            break;
        case 3:
            rx_buf[rx_got++] = b;
            if (rx_got >= rx_want) {
                handle_frame(rx_buf, rx_want);
                rx_state = 0;
            }
            break;
        }
    }
}

/* ------------------------------------------------------------ TCP connection */

static void close_sock(enum mc_state next_state, const char *msg)
{
    if (sock >= 0) {
        sl_Close((_i16)sock);
        sock = -1;
    }
    sock_connecting = 0;
    got_self_info = 0;
    app_start_at = 0;
    app_start_retries = 0;
    rx_state = 0;
    want_next_msg = 0;
    ch_fetch_next = -1;
    discover_adv_at = 0;
    taskENTER_CRITICAL();
    st.state = next_state;
    if (msg)
        format(st.info, sizeof st.info, "%s", msg);
    seq_no++;
    taskEXIT_CRITICAL();
}

static void on_tcp_connected(uint32_t now)
{
    sock_connecting = 0;
    got_self_info = 0;
    app_start_retries = 0;
    /* Give Heltec SerialWifiInterface 150 ms to accept client before APP_START */
    app_start_at = now + 150u;
    last_sync_at = now;
    last_rx_at = now;
    LOGI("TCP connected to %s:%u", st.host, (unsigned)st.port);
    taskENTER_CRITICAL();
    st.state = MC_CONNECTED;
    format(st.info, sizeof st.info, "Connecte %s:%u", st.host, (unsigned)st.port);
    seq_no++;
    taskEXIT_CRITICAL();
}

static void start_connect(void)
{
    char host[MC_HOST_MAX];
    uint16_t port;

    taskENTER_CRITICAL();
    format(host, sizeof host, "%s", st.host);
    port = st.port ? st.port : 5000;
    st.state = MC_CONNECTING;
    format(st.info, sizeof st.info, "Connexion %s:%u...", host, (unsigned)port);
    seq_no++;
    taskEXIT_CRITICAL();

    uint32_t ip = 0;
    if (!parse_ipv4(host, &ip)) {
        _u32 res = 0;
        if (sl_NetAppDnsGetHostByName((_i8 *)host, (_u16)strlen(host), &res, SL_AF_INET) < 0) {
            close_sock(MC_ERROR, "DNS introuvable");
            retry_at = now_ms() + MC_RETRY_MS;
            return;
        }
        ip = res;
    }

    _i16 s = sl_Socket(SL_AF_INET, SL_SOCK_STREAM, 0);
    if (s < 0) {
        close_sock(MC_ERROR, "Erreur socket");
        retry_at = now_ms() + MC_RETRY_MS;
        return;
    }
    SlSockNonblocking_t nb = { .NonBlockingEnabled = 1 };
    sl_SetSockOpt(s, SL_SOL_SOCKET, SL_SO_NONBLOCKING, &nb, sizeof nb);

    memset(&conn_sa, 0, sizeof conn_sa);
    conn_sa.sin_family = SL_AF_INET;
    conn_sa.sin_port = sl_Htons(port);
    conn_sa.sin_addr.s_addr = sl_Htonl(ip);

    _i16 r = sl_Connect(s, (SlSockAddr_t *)&conn_sa, sizeof conn_sa);
    if (r == 0 || r == SL_ERROR_BSD_EISCONN) {
        sock = s;
        on_tcp_connected(now_ms());
    } else if (r == SL_ERROR_BSD_EALREADY || r == SL_ERROR_BSD_EAGAIN) {
        sock = s;
        sock_connecting = 1;
        retry_at = now_ms() + MC_RETRY_MS;
    } else {
        sl_Close(s);
        close_sock(MC_ERROR, "Echec TCP (Heltec allume?)");
        retry_at = now_ms() + MC_RETRY_MS;
    }
}

int meshcore_poll(int wifi_connected)
{
    uint32_t now = now_ms();

    if (!wifi_connected || !want_on) {
        if (sock >= 0 || st.state != MC_OFF)
            close_sock(MC_OFF, wifi_connected ? "Deconnecte" : "En attente Wi-Fi");
        return 0;
    }
    if (req_reconnect) {
        req_reconnect = 0;
        close_sock(MC_CONNECTING, "Reconnexion...");
        retry_at = 0;
    }
    if (sock < 0) {
        if (!retry_at || (int32_t)(now - retry_at) >= 0)
            start_connect();
        return 0;
    }

    if (sock_connecting) {
        /* TI SimpleLink requires polling sl_Connect() on non-blocking sockets
         * until it returns 0 (SL_RET_CODE_OK) or SL_ERROR_BSD_EISCONN. */
        _i16 r = sl_Connect((_i16)sock, (SlSockAddr_t *)&conn_sa, sizeof conn_sa);
        if (r == 0 || r == SL_ERROR_BSD_EISCONN) {
            on_tcp_connected(now);
            return 1;
        }
        if (r != SL_ERROR_BSD_EALREADY && r != SL_ERROR_BSD_EAGAIN) {
            close_sock(MC_ERROR, "Refus TCP (port 5000)");
            retry_at = now + MC_RETRY_MS;
            return 0;
        }
        if ((int32_t)(now - retry_at) >= 0) {
            close_sock(MC_ERROR, "Timeout TCP (port 5000)");
            retry_at = now + MC_RETRY_MS;
        }
        return 0;
    }

    /* Handshake: send CMD_DEVICE_QUERY + CMD_APP_START after short settle delay,
     * and retry up to 3 times if RESP_CODE_SELF_INFO does not arrive. */
    if (!got_self_info && app_start_at && (int32_t)(now - app_start_at) >= 0) {
        send_device_query_and_start();
        if (++app_start_retries < 4)
            app_start_at = now + 2000u;
        else
            app_start_at = 0;
    }

    /* Paced channel list sync (0..15, 60 ms spacing to respect Heltec send_queue),
     * followed by CMD_GET_CONTACTS once all channel slots have been queried. */
    if (ch_fetch_next >= 0 && ch_fetch_next < MC_MAX_CHANNELS &&
        (int32_t)(now - ch_fetch_at) >= 0) {
        send_get_channel((uint8_t)ch_fetch_next);
        ch_fetch_next++;
        ch_fetch_at = now + 60u;
        if (ch_fetch_next >= MC_MAX_CHANNELS) {
            ch_fetch_next = -1;
            if (contacts_after_ch) {
                contacts_after_ch = 0;
                send_get_contacts();
            }
        }
    }

    /* Handle queued outgoing actions */
    if (want_next_msg) {
        want_next_msg = 0;
        send_sync_next();
    }
    if (req_sync) {
        req_sync = 0;
        if (!got_self_info)
            send_device_query_and_start();
        send_get_batt();
        ch_fetch_next = 0;
        ch_fetch_at = now + 80u;
        contacts_after_ch = 1;
        send_sync_next();
        last_sync_at = now;
    }
    if (req_discover) {
        req_discover = 0;
        /* Step 1: Official 0-hop Node Discover Request (nodes reply via PUSH 0x8E) */
        send_node_discover_req(discover_tag);
        send_get_batt();
        ch_fetch_next = 0;
        ch_fetch_at = now + 100u;
        /* Step 2: 1.5 s later, send 0-hop self-advert + refresh contacts table */
        discover_adv_at = now + 1500u;
    }
    if (discover_adv_at && (int32_t)(now - discover_adv_at) >= 0) {
        discover_adv_at = 0;
        uint8_t p0[2] = { CMD_SEND_SELF_ADVERT, 0 };
        send_frame(p0, 2);
        send_get_contacts();
    }
    if (req_advert) {
        req_advert = 0;
        uint8_t p[2] = { CMD_SEND_SELF_ADVERT, 1 };
        send_frame(p, 2);
    }
    if (set_ch_pending) {
        uint8_t p[50];
        uint8_t idx;
        memset(p, 0, sizeof p);
        taskENTER_CRITICAL();
        idx = set_ch_idx;
        p[0] = CMD_SET_CHANNEL;
        p[1] = idx;
        memcpy(p + 2, set_ch_name, MC_NAME_MAX);
        memcpy(p + 34, set_ch_secret, 16);
        set_ch_pending = 0;
        taskEXIT_CRITICAL();
        if (send_frame(p, 50) == 0) {
            ch_fetch_next = idx;
            ch_fetch_at = now + 80u;
        }
    }
    if (tx_pending) {
        char body[MC_TEXT_MAX];
        uint8_t ch;
        taskENTER_CRITICAL();
        ch = tx_ch;
        format(body, sizeof body, "%s", tx_text);
        tx_pending = 0;
        taskEXIT_CRITICAL();

        int blen = (int)strlen(body);
        if (blen > 0 && blen <= 150) {
            uint8_t p[160];
            p[0] = CMD_SEND_CHANNEL_TXT_MSG;
            p[1] = 0;
            p[2] = ch;
            wr_u32(p + 3, now / 1000u + 1700000000u);
            memcpy(p + 7, body, (size_t)blen);
            if (send_frame(p, 7 + blen) == 0) {
                struct mc_msg m;
                memset(&m, 0, sizeof m);
                m.is_channel = 1;
                m.is_tx = 1;
                m.channel_idx = ch;
                format(m.sender, sizeof m.sender, "MOI");
                format(m.text, sizeof m.text, "%s", body);
                m.tick_ms = now;
                push_msg(&m, 1);
            }
        }
    }

    /* Periodic background sync + battery poll */
    if (now - last_sync_at > MC_SYNC_MS) {
        last_sync_at = now;
        if (!got_self_info)
            send_device_query_and_start();
        send_sync_next();
        send_get_batt();
    }

    /* Non-blocking TCP receive: drain aggressively so 350-contact bursts never stall */
    static uint8_t tmp[512];
    int got_any = 0;
    for (int iter = 0; iter < 16; iter++) {
        _i16 n = sl_Recv((_i16)sock, tmp, sizeof tmp, 0);
        if (n > 0) {
            last_rx_at = now;
            feed_bytes(tmp, n);
            got_any = 1;
        } else if (n == 0 || (n < 0 && n != SL_ERROR_BSD_EAGAIN)) {
            close_sock(MC_ERROR, "Liaison perdue, reconnexion...");
            retry_at = now + MC_RETRY_MS;
            break;
        } else {
            break;
        }
    }
    if (sock >= 0 && !got_any && (now - last_rx_at) > MC_RX_WD_MS) {
        close_sock(MC_ERROR, "Inactif, reconnexion...");
        retry_at = now + 1000u;
    }
    return got_any;
}

/* ------------------------------------------------------------ SD config & 20-msg journal */

static uint8_t cfg_buf[256]  __attribute__((aligned(4)));
static uint8_t log_buf[3584] __attribute__((aligned(4)));

static int parse_int(const char *s)
{
    int neg = 0, v = 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return neg ? -v : v;
}

static void load_msg_log(void)
{
    uint32_t cluster = 0, sz = 0;
    if (fat_find_in(ic705_dir, MC_LOG_FILE, 0, &cluster, &sz) ||
        sz == 0 || sz >= sizeof log_buf ||
        fat_load(cluster, sz, log_buf, sizeof log_buf))
        return;

    log_buf[sz] = 0;
    char *p = (char *)log_buf;
    struct mc_msg tmp[MC_LOG_KEEP];
    int n = 0;
    while (*p && n < MC_LOG_KEEP) {
        char *nl = p;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        char saved = *nl;
        *nl = 0;

        /* Format: is_ch|is_tx|ch_idx|snr_x4|sender|text */
        char *f[6];
        int nf = 0;
        char *q = p;
        f[nf++] = q;
        while (*q && nf < 6) {
            if (*q == '|') {
                *q = 0;
                f[nf++] = q + 1;
            }
            q++;
        }
        if (nf == 6 && f[5][0]) {
            struct mc_msg *m = &tmp[n];
            memset(m, 0, sizeof *m);
            m->is_channel = (uint8_t)(parse_int(f[0]) != 0);
            m->is_tx = (uint8_t)(parse_int(f[1]) != 0);
            m->channel_idx = (uint8_t)(parse_int(f[2]) & 0x0F);
            m->snr_x4 = (int8_t)parse_int(f[3]);
            format(m->sender, sizeof m->sender, "%s", f[4]);
            format(m->text, sizeof m->text, "%s", f[5]);
            n++;
        }

        if (!saved) break;
        p = nl + 1;
        while (*p == '\r' || *p == '\n') p++;
    }
    if (n > 0) {
        taskENTER_CRITICAL();
        if (msg_n == 0) {
            for (int i = 0; i < n; i++)
                msgs[i] = tmp[i];
            msg_n = n;
            seq_no++;
        }
        taskEXIT_CRITICAL();
        LOGI("loaded %d messages from %s", n, MC_LOG_FILE);
    }
}

static void save_msg_log(void)
{
    struct mc_msg snap[MC_LOG_KEEP];
    int n = 0;
    taskENTER_CRITICAL();
    n = msg_n < MC_LOG_KEEP ? msg_n : MC_LOG_KEEP;
    for (int i = 0; i < n; i++)
        snap[i] = msgs[i];
    taskEXIT_CRITICAL();

    int o = 0;
    for (int i = 0; i < n && o < (int)sizeof(log_buf) - 180; i++) {
        char s_clean[MC_NAME_MAX], t_clean[MC_TEXT_MAX];
        int k;
        for (k = 0; snap[i].sender[k] && k < MC_NAME_MAX - 1; k++)
            s_clean[k] = (snap[i].sender[k] == '|') ? ' ' : snap[i].sender[k];
        s_clean[k] = 0;
        for (k = 0; snap[i].text[k] && k < MC_TEXT_MAX - 1; k++)
            t_clean[k] = (snap[i].text[k] == '|') ? ' ' : snap[i].text[k];
        t_clean[k] = 0;
        o += format((char *)log_buf + o, (unsigned)(sizeof(log_buf) - (unsigned)o),
                    "%u|%u|%u|%d|%s|%s\n",
                    (unsigned)snap[i].is_channel, (unsigned)snap[i].is_tx,
                    (unsigned)snap[i].channel_idx, (int)snap[i].snr_x4,
                    s_clean, t_clean);
    }
    fat_write(ic705_dir, MC_LOG_FILE, log_buf, (uint32_t)o, MC_FILE_DATE, 0);
}

void meshcore_card_poll(void)
{
    if (!ic705_dir)
        return;
    if (!file_loaded) {
        file_loaded = 1;
        uint32_t cluster = 0, sz = 0;
        if (!fat_find_in(ic705_dir, MC_CFG_FILE, 0, &cluster, &sz) &&
            sz > 0 && sz < sizeof cfg_buf &&
            !fat_load(cluster, sz, cfg_buf, sizeof cfg_buf)) {
            cfg_buf[sz] = 0;
            char *p = (char *)cfg_buf;
            while (*p) {
                char *nl = p;
                while (*nl && *nl != '\n' && *nl != '\r') nl++;
                char saved = *nl;
                *nl = 0;
                if (strncmp(p, "HOST=", 5) == 0 && p[5]) {
                    taskENTER_CRITICAL();
                    format(st.host, sizeof st.host, "%s", p + 5);
                    taskEXIT_CRITICAL();
                } else if (strncmp(p, "PORT=", 5) == 0) {
                    unsigned v = 0;
                    for (char *d = p + 5; *d >= '0' && *d <= '9'; d++)
                        v = v * 10u + (unsigned)(*d - '0');
                    if (v > 0 && v <= 65535u) {
                        taskENTER_CRITICAL();
                        st.port = (uint16_t)v;
                        taskEXIT_CRITICAL();
                    }
                } else if (strncmp(p, "AUTO=", 5) == 0) {
                    int a = (p[5] == '1');
                    taskENTER_CRITICAL();
                    st.auto_connect = a;
                    taskEXIT_CRITICAL();
                    if (a)
                        want_on = 1;
                }
                if (!saved)
                    break;
                p = nl + 1;
                while (*p == '\r' || *p == '\n') p++;
            }
        }
    }
    if (!log_loaded) {
        log_loaded = 1;
        load_msg_log();
    }
    if (file_save_req) {
        file_save_req = 0;
        char host[MC_HOST_MAX];
        uint16_t port;
        int auto_c;
        taskENTER_CRITICAL();
        format(host, sizeof host, "%s", st.host);
        port = st.port ? st.port : 5000;
        auto_c = st.auto_connect;
        taskEXIT_CRITICAL();
        int n = format((char *)cfg_buf, sizeof cfg_buf,
                       "HOST=%s\nPORT=%u\nAUTO=%d\n", host, (unsigned)port, auto_c);
        fat_write(ic705_dir, MC_CFG_FILE, cfg_buf, (uint32_t)n, MC_FILE_DATE, 0);
    }
    if (log_save_req) {
        log_save_req = 0;
        save_msg_log();
    }
}

/* ------------------------------------------------------------ public API */

void meshcore_get_status(struct mc_status *out)
{
    taskENTER_CRITICAL();
    *out = st;
    taskEXIT_CRITICAL();
}

void meshcore_set_target(const char *host, uint16_t port)
{
    taskENTER_CRITICAL();
    if (host && host[0])
        format(st.host, sizeof st.host, "%s", host);
    if (port > 0)
        st.port = port;
    seq_no++;
    taskEXIT_CRITICAL();
    file_save_req = 1;
    if (want_on)
        req_reconnect = 1;
}

void meshcore_connect(int on)
{
    want_on = !!on;
    taskENTER_CRITICAL();
    st.auto_connect = want_on;
    seq_no++;
    taskEXIT_CRITICAL();
    file_save_req = 1;
    if (want_on)
        req_reconnect = 1;
}

void meshcore_sync(void)
{
    req_sync = 1;
}

void meshcore_discover(void)
{
    uint32_t now = now_ms();
    taskENTER_CRITICAL();
    nearby_n = 0;
    discover_tag = (now ^ (seq_no * 2654435761u) ^ 0x5A3C91E7u) | 1u;
    discover_until = now + 15000u;
    seq_no++;
    taskEXIT_CRITICAL();
    req_discover = 1;
}

int meshcore_discover_remaining_s(void)
{
    uint32_t until = discover_until;
    if (!until)
        return 0;
    int32_t rem = (int32_t)(until - now_ms());
    if (rem <= 0)
        return 0;
    return (int)((rem + 999) / 1000);
}

int meshcore_send_channel(uint8_t ch_idx, const char *text)
{
    if (!text || !text[0] || ch_idx >= MC_MAX_CHANNELS)
        return -1;
    taskENTER_CRITICAL();
    tx_ch = ch_idx;
    format(tx_text, sizeof tx_text, "%s", text);
    tx_pending = 1;
    taskEXIT_CRITICAL();
    return 0;
}

void meshcore_send_advert(void)
{
    req_advert = 1;
}

void meshcore_clear(void)
{
    taskENTER_CRITICAL();
    msg_n = 0;
    nearby_n = 0;
    discover_until = 0;
    if (st.state != MC_CONNECTED) {
        st.self_name[0] = 0;
        st.freq_hz = 0;
        st.batt_mv = 0;
        contact_n = 0;
    }
    seq_no++;
    taskEXIT_CRITICAL();
    if (!in_self_test)
        log_save_req = 1;
}

int meshcore_channel_get(int idx, struct mc_channel *out)
{
    int ok = 0;
    taskENTER_CRITICAL();
    if (idx >= 0 && idx < MC_MAX_CHANNELS) {
        *out = channels[idx];
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

int meshcore_channel_count(void)
{
    int c = 0;
    taskENTER_CRITICAL();
    for (int i = 0; i < MC_MAX_CHANNELS; i++)
        if (channels[i].active)
            c++;
    taskEXIT_CRITICAL();
    return c;
}

int meshcore_channel_msg_count(uint8_t idx)
{
    int c = 0;
    taskENTER_CRITICAL();
    for (int i = 0; i < msg_n; i++)
        if (msgs[i].is_channel && msgs[i].channel_idx == idx)
            c++;
    taskEXIT_CRITICAL();
    return c;
}

void meshcore_channel_name(uint8_t idx, char *out, int sz)
{
    taskENTER_CRITICAL();
    if (idx < MC_MAX_CHANNELS && channels[idx].active && channels[idx].name[0])
        format(out, (unsigned)sz, "%s", channels[idx].name);
    else if (idx == 0)
        format(out, (unsigned)sz, "Public");
    else
        format(out, (unsigned)sz, "Ch%u", (unsigned)idx);
    taskEXIT_CRITICAL();
}

int meshcore_active_channel(void)
{
    return (int)st.active_ch;
}

void meshcore_set_active_channel(int idx)
{
    if (idx < 0 || idx >= MC_MAX_CHANNELS)
        return;
    taskENTER_CRITICAL();
    st.active_ch = (uint8_t)idx;
    seq_no++;
    taskEXIT_CRITICAL();
}

int meshcore_next_channel(void)
{
    int next = 0;
    taskENTER_CRITICAL();
    int cur = (int)st.active_ch;
    for (int step = 1; step <= MC_MAX_CHANNELS; step++) {
        int i = (cur + step) % MC_MAX_CHANNELS;
        if (channels[i].active) {
            next = i;
            break;
        }
    }
    st.active_ch = (uint8_t)next;
    seq_no++;
    taskEXIT_CRITICAL();
    return next;
}

static int find_free_channel_slot(const char *match_name)
{
    if (match_name) {
        for (int i = 1; i < MC_MAX_CHANNELS; i++)
            if (channels[i].active && strcmp(channels[i].name, match_name) == 0)
                return i;
    }
    for (int i = 1; i < MC_MAX_CHANNELS; i++)
        if (!channels[i].active)
            return i;
    return MC_MAX_CHANNELS - 1;
}

int meshcore_add_hashtag_channel(const char *raw_name)
{
    if (!raw_name || !raw_name[0])
        return -1;
    char norm[MC_NAME_MAX];
    int o = 0;
    if (raw_name[0] != '#')
        norm[o++] = '#';
    for (int i = 0; raw_name[i] && o < MC_NAME_MAX - 1; i++) {
        char c = raw_name[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != ' ')
            norm[o++] = c;
    }
    norm[o] = 0;
    if (o < 2)
        return -1;

    uint8_t hash[32];
    sha256_short((const uint8_t *)norm, (unsigned)o, hash);

    taskENTER_CRITICAL();
    int slot = find_free_channel_slot(norm);
    set_ch_idx = (uint8_t)slot;
    memset(set_ch_name, 0, sizeof set_ch_name);
    format(set_ch_name, sizeof set_ch_name, "%s", norm);
    memcpy(set_ch_secret, hash, 16);
    set_ch_pending = 1;

    channels[slot].idx = (uint8_t)slot;
    channels[slot].active = 1;
    format(channels[slot].name, sizeof channels[slot].name, "%s", norm);
    memcpy(channels[slot].secret, hash, 16);
    st.active_ch = (uint8_t)slot;
    seq_no++;
    taskEXIT_CRITICAL();
    return slot;
}

int meshcore_add_private_channel(const char *raw_name, char *hex_out, int hex_sz)
{
    if (!raw_name || !raw_name[0])
        return -1;
    char clean[MC_NAME_MAX];
    int o = 0;
    for (int i = 0; raw_name[i] && o < MC_NAME_MAX - 1; i++) {
        char c = raw_name[i];
        if (c >= 32 && c < 127)
            clean[o++] = c;
    }
    clean[o] = 0;
    if (o == 0)
        return -1;

    /* Mix runtime entropy + name through SHA-256 to derive a 128-bit secret */
    uint8_t seed[48];
    uint8_t hash[32];
    memset(seed, 0, sizeof seed);
    wr_u32(seed + 0, now_ms());
    wr_u32(seed + 4, seq_no);
    wr_u32(seed + 8, st.rx_frames ^ ((uint32_t)st.batt_mv << 16));
    wr_u32(seed + 12, discover_tag ^ 0xA57C31F9u);
    int cl = o > 32 ? 32 : o;
    memcpy(seed + 16, clean, (size_t)cl);
    sha256_short(seed, (unsigned)(16 + cl), hash);

    taskENTER_CRITICAL();
    int slot = find_free_channel_slot(clean);
    set_ch_idx = (uint8_t)slot;
    memset(set_ch_name, 0, sizeof set_ch_name);
    format(set_ch_name, sizeof set_ch_name, "%s", clean);
    memcpy(set_ch_secret, hash, 16);
    set_ch_pending = 1;

    channels[slot].idx = (uint8_t)slot;
    channels[slot].active = 1;
    format(channels[slot].name, sizeof channels[slot].name, "%s", clean);
    memcpy(channels[slot].secret, hash, 16);
    st.active_ch = (uint8_t)slot;
    seq_no++;
    taskEXIT_CRITICAL();

    if (hex_out && hex_sz >= 33) {
        static const char hx[] = "0123456789abcdef";
        for (int k = 0; k < 16; k++) {
            hex_out[k * 2]     = hx[hash[k] >> 4];
            hex_out[k * 2 + 1] = hx[hash[k] & 15];
        }
        hex_out[32] = 0;
    }
    return slot;
}

int meshcore_set_channel(int idx, const char *name, const uint8_t secret[16])
{
    if (idx < 0 || idx >= MC_MAX_CHANNELS || !name || !name[0] || !secret)
        return -1;
    taskENTER_CRITICAL();
    set_ch_idx = (uint8_t)idx;
    memset(set_ch_name, 0, sizeof set_ch_name);
    format(set_ch_name, sizeof set_ch_name, "%s", name);
    memcpy(set_ch_secret, secret, 16);
    set_ch_pending = 1;

    channels[idx].idx = (uint8_t)idx;
    channels[idx].active = 1;
    format(channels[idx].name, sizeof channels[idx].name, "%s", name);
    memcpy(channels[idx].secret, secret, 16);
    st.active_ch = (uint8_t)idx;
    seq_no++;
    taskEXIT_CRITICAL();
    return idx;
}

int meshcore_del_channel(int idx)
{
    if (idx <= 0 || idx >= MC_MAX_CHANNELS)
        return -1;
    taskENTER_CRITICAL();
    set_ch_idx = (uint8_t)idx;
    memset(set_ch_name, 0, sizeof set_ch_name);
    memset(set_ch_secret, 0, 16);
    set_ch_pending = 1;

    channels[idx].idx = (uint8_t)idx;
    channels[idx].active = 0;
    channels[idx].name[0] = 0;
    memset(channels[idx].secret, 0, 16);
    if (st.active_ch == (uint8_t)idx)
        st.active_ch = 0;
    seq_no++;
    taskEXIT_CRITICAL();
    return 0;
}

int meshcore_nearby_count(void)
{
    int n;
    taskENTER_CRITICAL();
    n = nearby_n;
    taskEXIT_CRITICAL();
    return n;
}

int meshcore_nearby_get(int idx, struct mc_nearby *out)
{
    int ok = 0;
    taskENTER_CRITICAL();
    if (idx >= 0 && idx < nearby_n) {
        *out = nearby[idx];
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

int meshcore_contact_count(void)
{
    int n;
    taskENTER_CRITICAL();
    n = contact_n;
    taskEXIT_CRITICAL();
    return n;
}

int meshcore_contact_get(int idx, struct mc_contact *out)
{
    int ok = 0;
    taskENTER_CRITICAL();
    if (idx >= 0 && idx < contact_n) {
        *out = contacts[idx];
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

int meshcore_msg_count(void)
{
    int n;
    taskENTER_CRITICAL();
    n = msg_n;
    taskEXIT_CRITICAL();
    return n;
}

int meshcore_msg_get(int newest_idx, struct mc_msg *out)
{
    int ok = 0;
    taskENTER_CRITICAL();
    if (newest_idx >= 0 && newest_idx < msg_n) {
        *out = msgs[newest_idx];
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

uint32_t meshcore_seq(void)
{
    return seq_no;
}

/* ------------------------------------------------------------ protocol self-test */

static void inject_wire_frame(const uint8_t *payload, int len)
{
    uint8_t hdr[3] = { 0x3Eu, (uint8_t)(len & 0xFF), (uint8_t)(len >> 8) };
    feed_bytes(hdr, 3);
    feed_bytes(payload, len);
}

int meshcore_self_test(void)
{
    uint8_t f[160];

    in_self_test = 1;
    rx_state = 0;

    /* 1. Synthetic RESP_CODE_SELF_INFO with kHz frequency (869618 = 869.618 MHz) */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_SELF_INFO;
    f[1] = 1; f[2] = 22; f[3] = 22;
    wr_u32(f + 36, (uint32_t)47470000);
    wr_u32(f + 40, (uint32_t)550000);
    wr_u32(f + 48, 869618u);            /* real MeshCore kHz format */
    wr_u32(f + 52, 62500u);
    f[56] = 8; f[57] = 8;
    memcpy(f + 58, "Heltec-V3", 9);
    inject_wire_frame(f, 67);

    /* 2. Synthetic RESP_CODE_BATT_AND_STORAGE (4120 mV, 12/256 KB) */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_BATT_AND_STORAGE;
    f[1] = (uint8_t)(4120 & 0xFF);
    f[2] = (uint8_t)(4120 >> 8);
    wr_u32(f + 3, 12);
    wr_u32(f + 7, 256);
    inject_wire_frame(f, 11);

    /* 3. Synthetic RESP_CODE_CHANNEL_INFO slot 0 (Public) + slot 1 (#france) */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CHANNEL_INFO;
    f[1] = 0;
    memcpy(f + 2, "Public", 6);
    inject_wire_frame(f, 50);

    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CHANNEL_INFO;
    f[1] = 1;
    memcpy(f + 2, "#france", 7);
    sha256_short((const uint8_t *)"#france", 7, f + 34);
    inject_wire_frame(f, 50);

    /* 4. Synthetic RESP_CODE_CONTACT with GPS position */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CONTACT;
    f[1] = 0xAA; f[2] = 0xBB; f[3] = 0xCC; f[4] = 0x11; f[5] = 0x22; f[6] = 0x33;
    f[33] = MC_TYPE_REPEATER;
    f[35] = 1;
    memcpy(f + 100, "Relais-LoRa49", 13);
    wr_u32(f + 136, (uint32_t)47500000);
    wr_u32(f + 140, (uint32_t)600000);
    inject_wire_frame(f, 148);

    /* 5. Synthetic PUSH_CODE_CONTROL_DATA (0x8E) 0-hop Node Discover Response */
    memset(f, 0, sizeof f);
    f[0] = PUSH_CODE_CONTROL_DATA;
    f[1] = (uint8_t)(int8_t)(7 * 4);    /* RX SNR +7 dB */
    f[2] = (uint8_t)(int8_t)(-88);      /* RSSI -88 dBm */
    f[3] = 0;
    f[4] = CTL_TYPE_NODE_DISCOVER_RESP | MC_TYPE_REPEATER;
    f[5] = (uint8_t)(int8_t)(5 * 4);    /* TX SNR +5 dB */
    wr_u32(f + 6, 0x12345678u);
    f[10] = 0xAA; f[11] = 0xBB; f[12] = 0xCC; f[13] = 0x11; f[14] = 0x22; f[15] = 0x33;
    inject_wire_frame(f, 42);

    /* 6. Synthetic RESP_CODE_CHANNEL_MSG_RECV_V3 on #france (ch 1) */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CHANNEL_MSG_RECV_V3;
    f[1] = (uint8_t)(int8_t)(8 * 4);
    f[4] = 1;
    f[5] = 1;
    const char *cmsg = "Seb-Mobile: Test canal #france OK!";
    int cl = (int)strlen(cmsg);
    memcpy(f + 11, cmsg, (size_t)cl);
    inject_wire_frame(f, 11 + cl);

    /* 7. Synthetic RESP_CODE_CONTACT_MSG_RECV_V3 */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CONTACT_MSG_RECV_V3;
    f[1] = (uint8_t)(int8_t)(10 * 4);
    f[4] = 0xAA; f[5] = 0xBB; f[6] = 0xCC; f[7] = 0x11; f[8] = 0x22; f[9] = 0x33;
    f[10] = 0xFF;
    const char *dmsg = "73 depuis Relais-LoRa49";
    int dl = (int)strlen(dmsg);
    memcpy(f + 16, dmsg, (size_t)dl);
    inject_wire_frame(f, 16 + dl);

    in_self_test = 0;

    struct mc_status s;
    meshcore_get_status(&s);
    if (s.sf != 8 || s.freq_hz != 869618000u || s.batt_mv != 4120)
        return -1;
    if (meshcore_channel_count() < 2 || meshcore_contact_count() < 1 ||
        meshcore_nearby_count() < 1 || meshcore_msg_count() < 2)
        return -2;
    struct mc_msg m;
    if (!meshcore_msg_get(0, &m) || m.is_channel != 0)
        return -3;
    return 0;
}
