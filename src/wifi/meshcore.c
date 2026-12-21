/* MeshCore Companion Wi-Fi Client (meshcore.h).
 *
 * Pure integer C (zero VFP/NEON in wifi_task). Speaks the official MeshCore
 * Companion Radio Protocol v3 over TCP (default port 5000):
 *   Client -> Radio: '<' (0x3C), uint16 LE length, payload
 *   Radio -> Client: '>' (0x3E), uint16 LE length, payload
 *
 * Config persisted on microSD in \IC-705\MESHCORE.CFG. */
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
#define MC_FILE_DATE  0x5B87
#define MC_RETRY_MS   5000u
#define MC_SYNC_MS    30000u

/* Official MeshCore Companion Protocol v3 codes (MyMesh.cpp) */
#define CMD_APP_START                 1
#define CMD_SEND_CHANNEL_TXT_MSG      3
#define CMD_GET_CONTACTS              4
#define CMD_SEND_SELF_ADVERT          7
#define CMD_SYNC_NEXT_MESSAGE         10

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
#define RESP_CODE_CONTACT_MSG_RECV_V3 16
#define RESP_CODE_CHANNEL_MSG_RECV_V3 17

#define PUSH_CODE_ADVERT              0x80
#define PUSH_CODE_MSG_WAITING         0x83
#define PUSH_CODE_NEW_ADVERT          0x8A

static struct mc_status  st = { .host = "192.168.1.100", .port = 5000 };
static struct mc_contact contacts[MC_MAX_CONTACTS];
static int               contact_n;
static struct mc_msg     msgs[MC_MAX_MSGS];
static int               msg_n;
static volatile uint32_t seq_no;

/* Cross-task flags */
static volatile int want_on;
static volatile int req_reconnect;
static volatile int req_sync;
static volatile int req_advert;
static volatile int file_loaded;
static volatile int file_save_req;

/* Outbound message slot (GUI / console -> wifi_task) */
static volatile int tx_pending;
static uint8_t      tx_ch;
static char         tx_text[MC_TEXT_MAX];

/* wifi_task private TCP state */
static int      sock = -1;
static int      sock_connecting;
static SlSockAddrIn_t conn_sa;
static uint32_t retry_at, last_sync_at;
static uint8_t  rx_buf[320];
static int      rx_state;               /* 0=wait '>', 1=len_lo, 2=len_hi, 3=payload */
static uint16_t rx_want, rx_got;
static uint8_t  tx_frame[200];
static int      want_next_msg;

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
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
        } else if ((r == SL_ERROR_BSD_EAGAIN || r == SL_ERROR_BSD_ENOBUFS) && ++tries < 40) {
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            return -1;
        }
    }
    return 0;
}

static void send_app_start(void)
{
    uint8_t p[16];
    memset(p, 0, sizeof p);
    p[0] = CMD_APP_START;
    p[1] = 3;                           /* protocol v3 (with SNR in msg frames) */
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

/* ------------------------------------------------------------ protocol decode */

static void upsert_contact(const uint8_t *p, int len)
{
    /* Layout from MyMesh.cpp writeContactRespFrame():
     * [0]=code, [1..32]=pubkey, [33]=type, [34]=flags, [35]=path_len,
     * [36..99]=out_path[64], [100..131]=name[32], [132..135]=last_advert_ts,
     * [136..139]=gps_lat (deg*1e6), [140..143]=gps_lon (deg*1e6), [144..147]=lastmod */
    if (len < 132)
        return;
    struct mc_contact c;
    memset(&c, 0, sizeof c);
    memcpy(c.pubkey, p + 1, 6);
    c.type = p[33];
    c.path_len = p[35];
    int ni = 0;
    for (int i = 0; i < 31 && p[100 + i]; i++) {
        uint8_t ch = p[100 + i];
        if (ch >= 32 && ch < 127)
            c.name[ni++] = (char)ch;
    }
    c.name[ni] = 0;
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
    } else {
        if (contact_n < MC_MAX_CONTACTS)
            contact_n++;
        for (int i = contact_n - 1; i > 0; i--)
            contacts[i] = contacts[i - 1];
        contacts[0] = c;
    }
    seq_no++;
    taskEXIT_CRITICAL();
}

static void find_contact_name(const uint8_t key6[6], char out[MC_NAME_MAX])
{
    taskENTER_CRITICAL();
    for (int i = 0; i < contact_n; i++) {
        if (memcmp(contacts[i].pubkey, key6, 6) == 0) {
            format(out, MC_NAME_MAX, "%s", contacts[i].name);
            taskEXIT_CRITICAL();
            return;
        }
    }
    taskEXIT_CRITICAL();
    format(out, MC_NAME_MAX, "%02X%02X%02X", key6[0], key6[1], key6[2]);
}

static void push_msg(const struct mc_msg *m)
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
}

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

static void handle_frame(const uint8_t *p, int len)
{
    if (len < 1)
        return;
    uint8_t code = p[0];
    st.rx_frames++;

    if (code == RESP_CODE_SELF_INFO && len >= 58) {
        int32_t la = rd_i32(p + 36);
        int32_t lo = rd_i32(p + 40);
        taskENTER_CRITICAL();
        uint32_t raw_f = rd_u32(p + 48);
        st.tx_dbm = p[2];
        st.freq_hz = (raw_f > 0 && raw_f < 10000000u) ? (raw_f * 1000u) : raw_f;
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
            send_get_contacts();
            want_next_msg = 1;
        }
        return;
    }

    if (code == RESP_CODE_CONTACT || code == PUSH_CODE_NEW_ADVERT) {
        upsert_contact(p, len);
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
        int toff = off + 12 + (txt_type == 2 ? 4 : 0);  /* signed msg has 4-byte extra */
        if (toff < len)
            copy_clean_str(m.text, sizeof m.text, p + toff, len - toff);
        m.tick_ms = now_ms();
        push_msg(&m);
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
        /* MeshCore channel messages format: "SenderName: message body" */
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
            format(m.sender, sizeof m.sender, "#Ch%u", (unsigned)m.channel_idx);
            format(m.text, sizeof m.text, "%s", raw);
        }
        m.tick_ms = now_ms();
        push_msg(&m);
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
            if (b == 0x3Eu)             /* '>' radio -> client */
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
    rx_state = 0;
    want_next_msg = 0;
    taskENTER_CRITICAL();
    st.state = next_state;
    if (msg)
        format(st.info, sizeof st.info, "%s", msg);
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
    if (r == 0) {
        sock = s;
        sock_connecting = 0;
        taskENTER_CRITICAL();
        st.state = MC_CONNECTED;
        st.self_name[0] = 0;
        format(st.info, sizeof st.info, "Connecte %s:%u", host, (unsigned)port);
        seq_no++;
        taskEXIT_CRITICAL();
        send_app_start();
        last_sync_at = now_ms();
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
        _i16 r = sl_Connect((_i16)sock, (SlSockAddr_t *)&conn_sa, sizeof conn_sa);
        if (r == 0
#ifdef SL_ERROR_BSD_EISCONN
            || r == SL_ERROR_BSD_EISCONN
#endif
        ) {
            sock_connecting = 0;
            taskENTER_CRITICAL();
            st.state = MC_CONNECTED;
            st.self_name[0] = 0;
            format(st.info, sizeof st.info, "Connecte %s:%u", st.host, (unsigned)st.port);
            seq_no++;
            taskEXIT_CRITICAL();
            send_app_start();
            last_sync_at = now;
            return 1;
        }
        if (r != SL_ERROR_BSD_EALREADY && r != SL_ERROR_BSD_EAGAIN) {
            close_sock(MC_ERROR, "Echec TCP (Heltec allume?)");
            retry_at = now + MC_RETRY_MS;
            return 0;
        }
        if ((int32_t)(now - retry_at) >= 0) {
            close_sock(MC_ERROR, "Timeout TCP (port 5000)");
            retry_at = now + MC_RETRY_MS;
        }
        return 0;
    }

    /* Handle queued outgoing actions */
    if (want_next_msg) {
        want_next_msg = 0;
        send_sync_next();
    }
    if (req_sync) {
        req_sync = 0;
        send_get_contacts();
        send_sync_next();
        last_sync_at = now;
    }
    if (req_advert) {
        req_advert = 0;
        uint8_t p[2] = { CMD_SEND_SELF_ADVERT, 1 };     /* flood advert */
        send_frame(p, 2);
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
            p[1] = 0;                                   /* TXT_TYPE_PLAIN */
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
                push_msg(&m);
            }
        }
    }

    /* Periodic background sync (or retry APP_START if handshake hasn't replied yet) */
    if (!st.self_name[0] && (now - last_sync_at > 3000u)) {
        last_sync_at = now;
        send_app_start();
    } else if (now - last_sync_at > MC_SYNC_MS) {
        last_sync_at = now;
        send_sync_next();
    }

    /* Non-blocking TCP receive */
    uint8_t tmp[192];
    _i16 n = sl_Recv((_i16)sock, tmp, sizeof tmp, 0);
    if (n > 0) {
        feed_bytes(tmp, n);
        return 1;
    }
    if (n == 0 || (n < 0 && n != SL_ERROR_BSD_EAGAIN)) {
        close_sock(MC_ERROR, "Liaison perdue, reconnexion...");
        retry_at = now + MC_RETRY_MS;
    }
    return 0;
}

/* ------------------------------------------------------------ SD config */

static uint8_t cfg_buf[256] __attribute__((aligned(4)));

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

int meshcore_send_channel(uint8_t ch_idx, const char *text)
{
    if (!text || !text[0])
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
    seq_no++;
    taskEXIT_CRITICAL();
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

    rx_state = 0;

    /* 1. Synthetic RESP_CODE_SELF_INFO (Heltec V3 at 869.525 MHz, SF10, France) */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_SELF_INFO;
    f[1] = 1;                           /* CHAT */
    f[2] = 22;                          /* 22 dBm */
    f[3] = 22;
    wr_u32(f + 36, (uint32_t)47470000); /* 47.47 N */
    wr_u32(f + 40, (uint32_t)550000);   /* 0.55 E */
    wr_u32(f + 48, 869525000u);
    wr_u32(f + 52, 250000u);
    f[56] = 10;                         /* SF10 */
    f[57] = 5;                          /* CR5 */
    memcpy(f + 58, "Heltec-V3", 9);
    inject_wire_frame(f, 67);

    /* 2. Synthetic RESP_CODE_CONTACT with GPS position */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CONTACT;
    f[1] = 0xAA; f[2] = 0xBB; f[3] = 0xCC; f[4] = 0x11; f[5] = 0x22; f[6] = 0x33;
    f[33] = MC_TYPE_REPEATER;
    f[35] = 1;
    memcpy(f + 100, "Relais-LoRa49", 13);
    wr_u32(f + 136, (uint32_t)47500000);
    wr_u32(f + 140, (uint32_t)600000);
    inject_wire_frame(f, 148);

    /* 3. Synthetic RESP_CODE_CHANNEL_MSG_RECV_V3 */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CHANNEL_MSG_RECV_V3;
    f[1] = (uint8_t)(int8_t)(8 * 4);    /* +8.0 dB SNR */
    f[4] = 0;                           /* Public channel */
    f[5] = 1;                           /* 1 hop */
    const char *cmsg = "Seb-Mobile: Test MeshCore 868 OK!";
    int cl = (int)strlen(cmsg);
    memcpy(f + 11, cmsg, (size_t)cl);
    inject_wire_frame(f, 11 + cl);

    /* 4. Synthetic RESP_CODE_CONTACT_MSG_RECV_V3 */
    memset(f, 0, sizeof f);
    f[0] = RESP_CODE_CONTACT_MSG_RECV_V3;
    f[1] = (uint8_t)(int8_t)(10 * 4);   /* +10.0 dB SNR */
    f[4] = 0xAA; f[5] = 0xBB; f[6] = 0xCC; f[7] = 0x11; f[8] = 0x22; f[9] = 0x33;
    f[10] = 0xFF;                       /* direct */
    const char *dmsg = "73 depuis Relais-LoRa49";
    int dl = (int)strlen(dmsg);
    memcpy(f + 16, dmsg, (size_t)dl);
    inject_wire_frame(f, 16 + dl);

    struct mc_status s;
    meshcore_get_status(&s);
    if (s.sf != 10 || s.freq_hz != 869525000u)
        return -1;
    if (meshcore_contact_count() < 1 || meshcore_msg_count() < 2)
        return -2;
    struct mc_msg m;
    if (!meshcore_msg_get(0, &m) || m.is_channel != 0)
        return -3;
    return 0;
}
