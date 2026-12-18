/* The web page (web.h): an HTTP/1.1 server on port 80, every reply
 * "Connection: close", the Wi-Fi task alone calling SimpleLink.
 *
 *   GET  /                    the page (web_page.html, in APP.BIN)
 *   GET  /stream?p=PW         the console's output as server-sent events;
 *                             the first, "hello", says "BROWSER TOKEN"
 *   GET  /screen?s=B&t=T&p=PW the tiles drawn since this browser's last
 *                             look (gui/tiles.h): for each, its column
 *                             and row (a byte each), the length of what
 *                             follows (2 bytes, little-endian), then its
 *                             TILE_W x TILE_H RGB565 pixels, row by row,
 *                             run-length coded (encode_tile). No length
 *                             for the whole: it ends with the connection.
 *                             Nothing new: held until there is, at most
 *                             WAIT_MS, then 204
 *   POST /type?s=B&t=T&p=PW   keys typed into the console
 *   POST /ui?s=B&t=T&p=PW     controls, a line each (web_set_input)
 *   GET  /audio?s=B&t=T&p=PW  the receive audio as it comes: 16 kHz, pairs
 *                             of 16-bit little-endian samples, left then
 *                             right (the same twice but in WFM stereo),
 *                             from AUDIO_BACK ago (the DSP sends it while
 *                             someone listens: radio_want_audio)
 *
 * Each event stream is a browser: a console link of its own (the log kept
 * so far first, then what comes) and a screen viewer of its own. A third
 * takes the place of the oldest. Its token (the session's number) goes
 * with every other request; a stale one is answered 409 and the page
 * starts again.
 *
 * With CONSOLE_PASSWORD set, every request but the page's own carries it
 * (p=); a wrong one is answered 403 and the page asks for it. It goes as
 * plain text, as on port 7050.
 *
 * The NWP's own web server (TI's, port 80 too) is stopped for the
 * module's session: nothing here is persistent. */
#define LOG_TAG "web"
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "wifi.h"
#include "nwp.h"
#include "ring.h"
#include "tiles.h"
#include "web_server.h"
#include "tci_server.h"
#include "radio.h"
#include "bt.h"
#include "charger.h"

#define CONNS      8                    /* connections at once; the NWP has 16 sockets */
#define REQ_MAX    1024                 /* a request, header and body */
#define OUT_MAX    1460                 /* one TCP segment */
#define TX_SIZE    16384                /* the console's output, per browser */
#define RX_SIZE    1024                 /* typed, per browser; both powers of 2 */
#define WAIT_MS    20000                /* a screen request with nothing new: 204 after this */
#define PING_MS    15000                /* an event stream with nothing to say: a comment */
#define IDLE_MS    10000                /* a request not complete after this: closed */
#define RETRY_MS   5000                 /* the server socket again after a failure */
#define EVENT_IN   400                  /* console bytes per event: at most 3x that escaped */
#define TILE_PIXELS (TILE_W * TILE_H)
#define TILE_CODED (4 + TILE_PIXELS * 2 + (TILE_PIXELS + 127) / 128)  /* at most */
#define AUDIO_N    32768                /* receive audio kept: 2 s at 16 kHz, a power of 2 */
#define AUDIO_BACK 1600                 /* a new listener starts 100 ms back */

extern const char web_page[], web_page_end[];

enum conn_state {
    C_FREE,
    C_REQUEST,                          /* the request coming */
    C_REPLY,                            /* the answer going, then closed */
    C_STREAM,                           /* an event stream: open while the browser is */
    C_PARKED,                           /* a screen request: waiting for a change */
    C_AUDIO,                            /* the receive audio: open while the browser is */
};

enum body { B_NONE, B_PAGE, B_SCREEN, B_EVENTS, B_AUDIO };

struct conn {
    int sd;
    enum conn_state st;
    uint32_t at;                        /* when it came; a stream: when it last said something */
    uint32_t ip;
    char req[REQ_MAX + 1];
    int req_len;
    uint8_t out[OUT_MAX];               /* going: out[out_off..out_len) */
    int out_len, out_off;
    enum body body;                     /* what comes after out */
    const uint8_t *src;                 /* B_PAGE */
    uint32_t src_left;
    uint32_t tiles[TILE_WORDS];         /* B_SCREEN: the tiles left to send */
    uint8_t coded[TILE_CODED];          /* the one going, coded (encode_tile) */
    int coded_len, coded_off;
    int browser;                        /* a stream's, a screen request's */
    uint32_t audio_at;                  /* B_AUDIO: the next sample, as audio_in counts */
};

struct browser {
    volatile unsigned session;          /* the console's: 0 none */
    unsigned token;                     /* the page's proof: its session's number */
    int stream;                         /* its event stream (conns[]), -1 none */
    struct ring rx, tx;
    uint32_t crc[TILES];                /* each tile as last sent */
    uint32_t known[TILE_WORDS];         /* which crc[] are */
    int leds;                           /* the LEDs as last sent (leds_now); -1 not yet */
};

static uint8_t rx_bufs[WEB_BROWSERS][RX_SIZE], tx_bufs[WEB_BROWSERS][TX_SIZE];
static struct browser browsers[WEB_BROWSERS] = {
    { .stream = -1, .rx = { rx_bufs[0], RX_SIZE, 0, 0 }, .tx = { tx_bufs[0], TX_SIZE, 0, 0 } },
    { .stream = -1, .rx = { rx_bufs[1], RX_SIZE, 0, 0 }, .tx = { tx_bufs[1], TX_SIZE, 0, 0 } },
};
static unsigned sessions;               /* the last number given */

/* the Wi-Fi task's own */
static struct conn conns[CONNS];
static int conns_ready;
static int listen_sd = -1;
static int failed;
static uint32_t failed_at;
static int ti_server_stopped;
static char password[WIFI_PASS_MAX + 1];
static int (*input)(char *line);
static int audio_on;                    /* asked of the DSP */

/* the receive audio: the radio task writes (web_audio_sample), the Wi-Fi
 * task reads behind it, each listener at its own place. audio[] is the
 * left channel (or mono), audio_r[] the right: a copy of the left, then
 * the DSP's right when one comes (web_audio_right). A listener reads a
 * sample a little behind the newest (AUDIO_BACK), so its right is in. */
static int16_t audio[AUDIO_N], audio_r[AUDIO_N];
static volatile uint32_t audio_in;      /* samples so far */

void web_audio_sample(int16_t s)
{
    audio[audio_in % AUDIO_N] = s;
    audio_r[audio_in % AUDIO_N] = s;
    __asm__ volatile("" ::: "memory");  /* the sample in place before the count */
    audio_in++;
}

void web_audio_right(int16_t s)
{
    if (audio_in)
        audio_r[(audio_in - 1) % AUDIO_N] = s;  /* the last left's partner */
}

uint32_t web_audio_count(void)
{
    return audio_in;
}

int16_t web_audio_at(uint32_t i)        /* the TCI server's: mono */
{
    return (int16_t)((audio[i % AUDIO_N] + audio_r[i % AUDIO_N]) / 2);
}

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* ------------------------------------------------------------ the console's links */

static int link_write(int b, const void *p, int n)
{
    int k = (int)ring_put(&browsers[b].tx, p, n);

    if (k)
        nwp_wake();                     /* the Wi-Fi task sends it */
    return k;
}

static void link_wait(void)
{
    vTaskDelay(1);                      /* the Wi-Fi task sends meanwhile */
}

#define LINK(b)                                                                           \
    static unsigned session_##b(void) { return browsers[b].session; }                    \
    static int read_##b(void *p, int n) { return (int)ring_get(&browsers[b].rx, p, n); } \
    static int write_##b(const void *p, int n) { return link_write(b, p, n); }
LINK(0)
LINK(1)

const struct remote_link web_links[WEB_BROWSERS] = {
    { session_0, read_0, write_0, link_wait },
    { session_1, read_1, write_1, link_wait },
};

/* ------------------------------------------------------------ connections */

static void say_ip(const char *what, uint32_t ip, int b)
{
    LOGI("%s %lu.%lu.%lu.%lu (%d)", what, ip >> 24 & 255, ip >> 16 & 255, ip >> 8 & 255,
         ip & 255, b);
}

static void conn_close(struct conn *c)
{
    if (c->sd >= 0)
        sl_Close(c->sd);
    if (c->st == C_STREAM) {
        struct browser *w = &browsers[c->browser];

        w->session = 0;                 /* the console sees the browser gone */
        w->stream = -1;
        say_ip("browser gone:", c->ip, c->browser);
    }
    c->sd = -1;
    c->st = C_FREE;
}

static void set_nonblocking(int sd)
{
    SlSockNonblocking_t nb = { .NonBlockingEnabled = 1 };

    sl_SetSockOpt(sd, SL_SOL_SOCKET, SL_SO_NONBLOCKING, &nb, sizeof nb);
}

static struct conn *free_conn(void)
{
    for (int i = 0; i < CONNS; i++)
        if (conns[i].st == C_FREE)
            return &conns[i];
    return 0;
}

static void accept_one(void)
{
    SlSockAddrIn_t from;
    SlSocklen_t len = sizeof from;
    struct conn *c = free_conn();
    int sd;

    if (!c)
        return;
    sd = sl_Accept(listen_sd, (SlSockAddr_t *)&from, &len);
    if (sd < 0) {
        if (sd != SL_ERROR_BSD_EAGAIN) {
            LOGW("accept: %d", sd);
            sl_Close(listen_sd);        /* a new server socket next time */
            listen_sd = -1;
        }
        return;
    }
    set_nonblocking(sd);
    c->sd = sd;
    c->st = C_REQUEST;
    c->at = now_ms();
    c->ip = __builtin_bswap32(from.sin_addr.s_addr);
    c->req_len = 0;
}

/* ------------------------------------------------------------ answers */

/* the status line and header into out; @len < 0: no length (a stream) */
static void reply_start(struct conn *c, const char *status, const char *type, long len)
{
    char *o = (char *)c->out;
    int n = format(o, OUT_MAX, "HTTP/1.1 %s\r\n", status);

    if (type)
        n += format(o + n, OUT_MAX - n, "Content-Type: %s\r\n", type);
    if (len >= 0)
        n += format(o + n, OUT_MAX - n, "Content-Length: %lu\r\n", (unsigned long)len);
    n += format(o + n, OUT_MAX - n, "Cache-Control: no-store\r\nConnection: close\r\n\r\n");
    c->out_len = n;
    c->out_off = 0;
    c->st = C_REPLY;
    c->body = B_NONE;
}

static void reply_short(struct conn *c, const char *status)
{
    reply_start(c, status, 0, 0);
}

/* Of the tiles drawn since the last look, those that look different from
 * what this browser was sent: LVGL draws again more than changed (areas
 * next to each other are joined). Returns how many are left in c->tiles. */
static int changed_tiles(struct conn *c)
{
    struct browser *w = &browsers[c->browser];
    int n = 0;

    if (!tiles_take(c->browser, c->tiles))
        return 0;
    for (int t = 0; t < TILES; t++) {
        const uint8_t *fb;
        uint32_t crc = 0;

        if (!(c->tiles[t / 32] & 1u << (t % 32)))
            continue;
        fb = (const uint8_t *)FB + ((t / TILE_COLS) * TILE_H * LCD_W + (t % TILE_COLS) * TILE_W) * 2;
        for (int y = 0; y < TILE_H; y++)
            crc = crc32_more(crc, fb + y * LCD_W * 2, TILE_W * 2);
        if ((w->known[t / 32] & 1u << (t % 32)) && w->crc[t] == crc) {
            c->tiles[t / 32] &= ~(1u << (t % 32));      /* as it was */
            continue;
        }
        w->crc[t] = crc;
        w->known[t / 32] |= 1u << (t % 32);
        n++;
    }
    return n;
}

static void reply_screen(struct conn *c)
{
    reply_start(c, "200 OK", "application/octet-stream", -1);   /* the close ends it */
    c->body = B_SCREEN;
    c->coded_len = c->coded_off = 0;
}

/* the next tile still to send; -1 none */
static int next_tile(struct conn *c)
{
    for (int i = 0; i < TILE_WORDS; i++)
        if (c->tiles[i])
            return i * 32 + __builtin_ctz(c->tiles[i]);
    return -1;
}

/* Tile t from the frame buffer into d, as /screen sends it: its column,
 * its row, the length of the rest (2 bytes, little-endian), then its
 * pixels (RGB565, little-endian) row by row in pieces, each after a byte:
 *   0..127    that many plus one pixels, each as it is
 *   128..255  one pixel, that many less 126 times (2..129)
 * The screen is mostly even areas: a tile is often a few dozen bytes,
 * where it was 1026. Returns the length of the whole. */
static int encode_tile(int t, uint8_t *d)
{
    uint16_t px[TILE_PIXELS];
    int col = t % TILE_COLS, row = t / TILE_COLS, n = 4, lit = -1, lits = 0;

    for (int y = 0; y < TILE_H; y++)
        memcpy(px + y * TILE_W, (const void *)(FB + (row * TILE_H + y) * LCD_W + col * TILE_W),
               TILE_W * 2);
    for (int i = 0; i < TILE_PIXELS; ) {
        int run = 1;

        while (i + run < TILE_PIXELS && px[i + run] == px[i] && run < 129)
            run++;
        if (run >= 2) {                 /* a run */
            d[n++] = (uint8_t)(128 + run - 2);
            lit = -1;
        } else {                        /* one more as it is */
            if (lit < 0 || lits == 128) {
                lit = n++;
                lits = 0;
            }
            d[lit] = (uint8_t)lits++;
        }
        d[n++] = (uint8_t)px[i];
        d[n++] = (uint8_t)(px[i] >> 8);
        i += run;
    }
    d[0] = (uint8_t)col;
    d[1] = (uint8_t)row;
    d[2] = (uint8_t)(n - 4);
    d[3] = (uint8_t)((n - 4) >> 8);
    return n;
}

/* B_SCREEN: tiles into out, each coded as it is taken from the frame
 * buffer. One drawn again meanwhile is marked again, and goes with the
 * next answer. */
static void fill_screen(struct conn *c)
{
    while (c->out_len < OUT_MAX) {
        int n;

        if (c->coded_off == c->coded_len) {
            int t = next_tile(c);

            if (t < 0)
                return;
            c->tiles[t / 32] &= ~(1u << (t % 32));
            c->coded_len = encode_tile(t, c->coded);
            c->coded_off = 0;
        }
        n = c->coded_len - c->coded_off;
        if (n > OUT_MAX - c->out_len)
            n = OUT_MAX - c->out_len;
        memcpy(c->out + c->out_len, c->coded + c->coded_off, n);
        c->out_len += n;
        c->coded_off += n;
    }
}

/* B_EVENTS: the console's output as one event, '%' and control
 * characters as %XX (the page undoes it); with nothing for a while, a
 * comment, which finds a browser gone */
/* the front panel's LEDs as they are: bit 0 RX, bit 1 TX, as written to
 * the sub-CPU (radio_sub2_send); bit 2 CHARGE (charger.c); and bit 3 the
 * page's STEREO, WFM's pilot found (radio.stereo) */
static int leds_now(void)
{
    uint8_t r2 = radio_sub2_sent;

    return (r2 == 0xFF ? 0 : r2 & 3) | (charger.charging ? 4 : 0) |
           (radio.stereo && radio.mode == RADIO_WFM ? 8 : 0);
}

static void fill_events(struct conn *c)
{
    static const char hex[] = "0123456789ABCDEF";
    struct browser *w = &browsers[c->browser];
    uint8_t in[EVENT_IN];
    uint32_t n;
    char *o = (char *)c->out;
    int k = 0, leds = leds_now();

    if (leds != w->leds) {              /* an "led" event first: "RX TX CHARGE STEREO", 0 or 1 each */
        w->leds = leds;
        c->out_len = format(o, OUT_MAX, "event: led\ndata: %d %d %d %d\n\n", leds & 1, leds >> 1 & 1,
                            leds >> 2 & 1, leds >> 3 & 1);
        c->at = now_ms();
        return;
    }
    n = ring_get(&w->tx, in, sizeof in);
    if (!n) {
        if (now_ms() - c->at > PING_MS) {
            c->at = now_ms();
            c->out_len = format(o, OUT_MAX, ": ping\n\n");
        }
        return;
    }
    memcpy(o, "data: ", 6);
    k = 6;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t ch = in[i];

        if (ch == '%' || ch < 32 || ch == 127) {
            o[k++] = '%';
            o[k++] = hex[ch >> 4];
            o[k++] = hex[ch & 15];
        } else {
            o[k++] = ch;
        }
    }
    o[k++] = '\n';
    o[k++] = '\n';
    c->out_len = k;
    c->at = now_ms();
}

/* B_AUDIO: the samples that came since, left and right, little-endian.
 * Not the newest: its right may not be in yet */
static void fill_audio(struct conn *c)
{
    uint32_t in = audio_in - 1, n = in - c->audio_at;

    if (n > AUDIO_N - AUDIO_BACK) {     /* fallen behind by most of the ring: catch up */
        c->audio_at = in - AUDIO_BACK;
        n = AUDIO_BACK;
    }
    if (n > OUT_MAX / 4)
        n = OUT_MAX / 4;
    for (uint32_t i = 0; i < n; i++) {
        int16_t v = audio[(c->audio_at + i) % AUDIO_N];
        int16_t u = audio_r[(c->audio_at + i) % AUDIO_N];

        c->out[4 * i] = (uint8_t)v;
        c->out[4 * i + 1] = (uint8_t)(v >> 8);
        c->out[4 * i + 2] = (uint8_t)u;
        c->out[4 * i + 3] = (uint8_t)(u >> 8);
    }
    c->audio_at += n;
    c->out_len = 4 * n;
}

/* the next of the answer into out; 0 if there is no more (for now) */
static int refill(struct conn *c)
{
    c->out_len = c->out_off = 0;
    switch (c->body) {
    case B_PAGE: {
        uint32_t n = c->src_left < OUT_MAX ? c->src_left : OUT_MAX;

        memcpy(c->out, c->src, n);
        c->src += n;
        c->src_left -= n;
        c->out_len = n;
        break;
    }
    case B_SCREEN:
        fill_screen(c);
        break;
    case B_EVENTS:
        fill_events(c);
        break;
    case B_AUDIO:
        fill_audio(c);
        break;
    default:
        break;
    }
    return c->out_len > 0;
}

/* ------------------------------------------------------------ requests */

/* a browser for a new event stream: a free one, or the oldest's place */
static int browser_take(void)
{
    struct browser *w;
    int b = -1;

    for (int i = 0; i < WEB_BROWSERS && b < 0; i++)
        if (!browsers[i].session)
            b = i;
    if (b < 0) {
        b = 0;
        for (int i = 1; i < WEB_BROWSERS; i++)
            if (browsers[i].token < browsers[b].token)
                b = i;
    }
    for (int i = 0; i < CONNS; i++)     /* the one before: its stream, its screen requests */
        if (conns[i].st != C_FREE && conns[i].st != C_REQUEST && conns[i].browser == b &&
            (conns[i].st == C_STREAM || conns[i].st == C_PARKED || conns[i].st == C_AUDIO ||
             conns[i].body == B_SCREEN))
            conn_close(&conns[i]);
    w = &browsers[b];
    ring_empty(&w->rx);
    ring_empty(&w->tx);
    w->token = ++sessions;
    w->session = w->token;              /* the console sees a new client */
    memset(w->known, 0, sizeof w->known);
    w->leds = -1;
    tiles_all(b);                       /* the whole screen first */
    return b;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* the query's @name, URL-decoded into @v; 0 if it is not there */
static int param(const char *q, const char *name, char *v, int size)
{
    int len = (int)strlen(name);

    while (q && *q) {
        if (!strncmp(q, name, len) && q[len] == '=') {
            int n = 0;

            for (q += len + 1; *q && *q != '&'; q++) {
                char ch = *q;

                if (ch == '+')
                    ch = ' ';
                else if (ch == '%' && hex_digit(q[1]) >= 0 && hex_digit(q[2]) >= 0) {
                    ch = (char)(hex_digit(q[1]) << 4 | hex_digit(q[2]));
                    q += 2;
                }
                if (n < size - 1)
                    v[n++] = ch;
            }
            v[n] = 0;
            return 1;
        }
        q = strchr(q, '&');
        if (q)
            q++;
    }
    return 0;
}

/* B and T name a browser whose page is still the one served */
static int browser_of(const char *q)
{
    char s[12], t[12];
    int ok1, ok2;
    uint32_t b, token;

    if (!param(q, "s", s, sizeof s) || !param(q, "t", t, sizeof t))
        return -1;
    b = parse_number(s, 10, &ok1);
    token = parse_number(t, 10, &ok2);
    if (!ok1 || !ok2 || b >= WEB_BROWSERS || !browsers[b].session || browsers[b].token != token)
        return -1;
    return (int)b;
}

/* a header's value (case ignored in the name); 0 if not there */
static const char *header(const char *h, const char *name)
{
    int len = (int)strlen(name);

    for (const char *p = h; (p = strchr(p, '\n')); ) {
        int i;

        p++;
        for (i = 0; i < len; i++) {
            char a = p[i], b = name[i];

            if (a >= 'A' && a <= 'Z')
                a += 32;
            if (b >= 'A' && b <= 'Z')
                b += 32;
            if (a != b)
                break;
        }
        if (i == len && p[len] == ':') {
            p += len + 1;
            while (*p == ' ')
                p++;
            return p;
        }
    }
    return 0;
}

static void serve(struct conn *c, char *body, int body_len)
{
    char *path = strchr(c->req, ' '), *q, *e, pass[WIFI_PASS_MAX + 1];
    int post = !strncmp(c->req, "POST ", 5), b;

    if (!path) {
        reply_short(c, "400 Bad Request");
        return;
    }
    path++;
    if ((e = strchr(path, ' ')))
        *e = 0;
    if ((q = strchr(path, '?')))
        *q++ = 0;
    if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
        reply_start(c, "200 OK", "text/html; charset=utf-8", web_page_end - web_page);
        c->body = B_PAGE;
        c->src = (const uint8_t *)web_page;
        c->src_left = web_page_end - web_page;
        return;
    }
    if (password[0] && (!param(q, "p", pass, sizeof pass) || strcmp(pass, password))) {
        reply_short(c, "403 Forbidden");
        return;
    }
    if (!strcmp(path, "/stream")) {
        b = browser_take();
        reply_start(c, "200 OK", "text/event-stream", -1);
        c->out_len += format((char *)c->out + c->out_len, OUT_MAX - c->out_len,
                             "retry: 2000\nevent: hello\ndata: %d %u\n\n", b, browsers[b].token);
        c->st = C_STREAM;
        c->body = B_EVENTS;
        c->browser = b;
        c->at = now_ms();
        browsers[b].stream = c - conns;
        say_ip("browser", c->ip, b);
        return;
    }
    if (!strcmp(path, "/screen") || !strcmp(path, "/audio") ||
        (post && (!strcmp(path, "/type") || !strcmp(path, "/ui")))) {
        if ((b = browser_of(q)) < 0) {
            reply_short(c, "409 Conflict");     /* the page starts again */
            return;
        }
        c->browser = b;
        if (path[1] == 'a') {
            reply_start(c, "200 OK", "application/octet-stream", -1);
            c->st = C_AUDIO;
            c->body = B_AUDIO;
            c->audio_at = audio_in - AUDIO_BACK;
            return;
        }
        if (path[1] == 's') {
            if (changed_tiles(c))
                reply_screen(c);
            else {
                c->st = C_PARKED;       /* until something is drawn */
                c->at = now_ms();
            }
            return;
        }
        if (path[1] == 't') {
            ring_put(&browsers[b].rx, body, body_len);
        } else {
            for (char *line = body; line && *line; ) {
                char *next = strchr(line, '\n');

                if (next)
                    *next++ = 0;
                if (input && *line && !input(line))
                    LOGW("not a control: %s", line);
                line = next;
            }
        }
        reply_short(c, "204 No Content");
        return;
    }
    reply_short(c, "404 Not Found");
}

/* more of a request; once whole, the answer */
static void request_in(struct conn *c)
{
    const char *cl;
    char *end;
    int r = sl_Recv(c->sd, c->req + c->req_len, REQ_MAX - c->req_len, 0);
    long body_len = 0;

    if (r == SL_ERROR_BSD_EAGAIN)
        return;
    if (r <= 0) {
        conn_close(c);
        return;
    }
    c->req_len += r;
    c->req[c->req_len] = 0;
    for (end = c->req; (end = strchr(end, '\r')); end++)
        if (!strncmp(end, "\r\n\r\n", 4))
            break;
    if (!end) {
        if (c->req_len >= REQ_MAX)
            reply_short(c, "431 Request Header Fields Too Large");
        return;
    }
    end[2] = 0;                         /* the header alone, for header() */
    if ((cl = header(c->req, "Content-Length")))
        for (; *cl >= '0' && *cl <= '9' && body_len <= REQ_MAX; cl++)
            body_len = body_len * 10 + (*cl - '0');     /* the line goes on: "\r\n" */
    if ((end + 4 - c->req) + body_len > REQ_MAX) {
        reply_short(c, "413 Content Too Large");
        return;
    }
    if (c->req + c->req_len < end + 4 + body_len) {
        end[2] = '\r';                  /* not all here yet */
        return;
    }
    end[4 + body_len] = 0;
    serve(c, end + 4, (int)body_len);
}

/* ------------------------------------------------------------ the Wi-Fi task's calls */

void web_set_input(int (*fn)(char *line))
{
    input = fn;
}

void web_config(const char *pass)
{
    format(password, sizeof password, "%s", pass ? pass : "");
}

void web_open(void)
{
    SlSockAddrIn_t a;
    int sd, r;

    if (!conns_ready) {
        for (int i = 0; i < CONNS; i++)
            conns[i].sd = -1;
        conns_ready = 1;
    }
    if (listen_sd >= 0 || (failed && now_ms() - failed_at < RETRY_MS))
        return;
    if (!ti_server_stopped) {
        /* TI's own server has port 80: stopped until the module's next start */
        r = sl_NetAppStop(SL_NETAPP_HTTP_SERVER_ID);
        if (r < 0)
            LOGI("TI's web server: %d", r);
        ti_server_stopped = 1;
    }
    sd = sl_Socket(SL_AF_INET, SL_SOCK_STREAM, SL_IPPROTO_TCP);
    if (sd < 0) {
        r = sd;
        goto fail;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = SL_AF_INET;
    a.sin_port = __builtin_bswap16(WEB_PORT);       /* network order */
    a.sin_addr.s_addr = SL_INADDR_ANY;
    if ((r = sl_Bind(sd, (SlSockAddr_t *)&a, sizeof a)) < 0 || (r = sl_Listen(sd, 4)) < 0) {
        sl_Close(sd);
        goto fail;
    }
    set_nonblocking(sd);
    listen_sd = sd;
    failed = 0;
    LOGI("listening on port %d", WEB_PORT);
    return;
fail:
    if (!failed)
        LOGW("no web server (%d); again in %d s", r, RETRY_MS / 1000);
    failed = 1;
    failed_at = now_ms();
}

int web_send(void)
{
    /* the TCI server's clients taking the audio count too: one owner of
     * radio_want_audio, or each would stop it under the other */
    int left = 0, listeners = tci_server_listeners();

    for (int i = 0; i < CONNS; i++) {
        struct conn *c = &conns[i];

        if (c->st == C_REQUEST && now_ms() - c->at > IDLE_MS) {
            conn_close(c);
            continue;
        }
        if (c->st == C_PARKED) {
            if (changed_tiles(c))
                reply_screen(c);
            else if (now_ms() - c->at > WAIT_MS)
                reply_short(c, "204 No Content");   /* the page asks again */
            else
                continue;
        }
        listeners += c->st == C_AUDIO;
        if (c->st != C_REPLY && c->st != C_STREAM && c->st != C_AUDIO)
            continue;
        for (int k = 0; ; k++) {
            int r;

            if (c->out_off == c->out_len && !refill(c)) {
                if (c->st == C_REPLY)
                    conn_close(c);      /* all of it went */
                break;
            }
            if (k == 16) {
                left = 1;               /* more: again soon, the others meanwhile */
                break;
            }
            r = sl_Send(c->sd, c->out + c->out_off, (_i16)(c->out_len - c->out_off), 0);
            if (r == SL_ERROR_BSD_EAGAIN || r == SL_ERROR_BSD_ENOBUFS) {
                left = 1;
                break;
            }
            if (r < 0) {
                conn_close(c);
                break;
            }
            c->out_off += r;
        }
    }
    if (!!listeners != audio_on) {      /* the DSP sends the audio while someone listens */
        audio_on = !!listeners;
        radio_want_audio = audio_on;
    }
    return left;
}

void web_fds(SlFdSet_t *rd, int *nfds)
{
    if (listen_sd >= 0 && free_conn()) {
        SL_SOCKET_FD_SET(listen_sd, rd);
        if (listen_sd + 1 > *nfds)
            *nfds = listen_sd + 1;
    }
    for (int i = 0; i < CONNS; i++) {
        struct conn *c = &conns[i];

        if (c->st == C_REQUEST || c->st == C_STREAM || c->st == C_PARKED || c->st == C_AUDIO) {
            SL_SOCKET_FD_SET(c->sd, rd);
            if (c->sd + 1 > *nfds)
                *nfds = c->sd + 1;
        }
    }
}

void web_reads(SlFdSet_t *rd)
{
    if (listen_sd >= 0 && (!rd || SL_SOCKET_FD_ISSET(listen_sd, rd)))
        for (int i = 0; i < 4 && listen_sd >= 0 && free_conn(); i++)
            accept_one();
    for (int i = 0; i < CONNS; i++) {
        struct conn *c = &conns[i];

        if (c->st == C_FREE || c->st == C_REPLY || (rd && !SL_SOCKET_FD_ISSET(c->sd, rd)))
            continue;
        if (c->st == C_REQUEST) {
            request_in(c);
        } else {
            /* a stream, the audio or a waiting screen request: nothing
             * more should come; the browser closing it does */
            uint8_t junk[64];
            int r = sl_Recv(c->sd, junk, sizeof junk, 0);

            if (r == 0 || (r < 0 && r != SL_ERROR_BSD_EAGAIN))
                conn_close(c);
        }
    }
}

void web_stop(void)
{
    for (int i = 0; i < CONNS; i++)
        if (conns[i].st != C_FREE)
            conn_close(&conns[i]);
    if (listen_sd >= 0) {
        sl_Close(listen_sd);
        listen_sd = -1;
        LOGI("server closed");
    }
    failed = 0;
    if (audio_on)
        radio_want_audio = audio_on = 0;
}

void web_lost(void)
{
    for (int i = 0; i < CONNS; i++) {
        conns[i].sd = -1;               /* the module stopped: its sockets with it */
        conn_close(&conns[i]);
    }
    listen_sd = -1;
    failed = 0;
    ti_server_stopped = 0;
    if (audio_on)
        radio_want_audio = audio_on = 0;
}

int web_browsers(void)
{
    int n = 0;

    for (int i = 0; i < WEB_BROWSERS; i++)
        n += browsers[i].session != 0;
    return n;
}
