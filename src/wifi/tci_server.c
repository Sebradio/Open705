/* The TCI server (tci_server.h): SimpleLink's sockets for tci.c, and the
 * radio as tci.c sees it. The Wi-Fi task alone calls it (netcon_poll), as
 * it does the web page; the radio is reached as the web page reaches it,
 * by radio_request and the receive audio web.c keeps. */
#define LOG_TAG "tci"
#include "FreeRTOS.h"
#include "task.h"
#include "lib.h"
#include "log.h"
#include "radio.h"
#include "remote.h"
#include "tci.h"
#include "tci_server.h"
#include "web.h"

#define RETRY_MS 5000                   /* the server socket again after a failure */
#define SEGMENT  1460                   /* one TCP segment a send */

static struct tci_client clients[TCI_CLIENTS];
static int sds[TCI_CLIENTS] = { -1, -1 };
static int listen_sd = -1;
static int enabled, failed;
static uint32_t failed_at;
static uint8_t seg[512];                /* what one recv takes: a client's frames are small */

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* ------------------------------------------------------------ the radio */

/* TCI's names for ours, by RADIO_*. TCI has no CW-R or RTTY of its own;
 * a program shown "cwr" or "rtty" knows the radio is not in one it can
 * set. The digital voice modes are all "dv". */
static const char *const mode_names[] = { "lsb", "usb", "cw", "cwr", "rtty", "am", "nfm", "wfm" };

/* those a client may set, and what they are here */
static const struct { const char *name; int mode; } settable[] = {
    { "lsb", RADIO_LSB }, { "usb", RADIO_USB }, { "cw", RADIO_CW }, { "am", RADIO_AM },
    { "nfm", RADIO_FM }, { "fm", RADIO_FM }, { "wfm", RADIO_WFM },
};

/* Tuning or switching the mode while the radio transmits would move the
 * signal on the air: refused, whoever transmits (the PTT, a digital mode,
 * the console's transmit). */
static int transmitting(void)
{
    return radio_tx.on || radio_want_tx > 0 || radio_tx_hold;
}

static void get(struct tci_radio *r)
{
    int m = radio.mode, s = radio.smeter;

    r->hz = radio.hz;
    r->mode = m >= 0 && m < (int)(sizeof mode_names / sizeof mode_names[0]) ? mode_names[m] : "dv";
    /* Inferred, not measured: S9 taken as the IARU's -73 dBm below 30 MHz
     * and -93 dBm above, with the radio's own dB over S9 (its calibration,
     * as the S-meter on the screen). A client wanting dBm gets about what
     * the meter shows, not a power measurement. */
    r->meter_valid = radio.rx && s >= 0;
    r->dbm_x10 = r->meter_valid ? ((r->hz < 30000000 ? -73 : -93) + radio_smeter_db(s)) * 10 : 0;
}

/* What was last asked of the radio, and when. A request takes the radio
 * task a moment; a client's modulation then vfo come together, and each
 * builds on the other: built on radio.hz and radio.mode alone, the vfo
 * would ask for the old mode back (and a modulation the old frequency). */
#define ASKED_MS 1000
static uint32_t asked_hz, asked_at;
static int asked_mode;

static void ask(uint32_t hz, int mode)
{
    asked_hz = hz;
    asked_mode = mode;
    asked_at = now_ms();
    radio_request(hz, mode);
}

/* the frequency and mode the radio is on, or is about to be */
static void heading(uint32_t *hz, int *mode)
{
    int recent = asked_hz && now_ms() - asked_at < ASKED_MS;

    *hz = recent ? asked_hz : radio.hz;
    *mode = recent ? asked_mode : radio.mode;
}

static int tune(uint32_t hz)
{
    uint32_t was;
    int mode;

    heading(&was, &mode);
    if (transmitting() || !radio_can_tune(hz) || !radio_mode_ok(mode, hz))
        return 0;
    ask(hz, mode);
    return 1;
}

static int mode(const char *name)
{
    uint32_t hz;
    int was;

    heading(&hz, &was);
    if (transmitting() || !hz)
        return 0;
    for (unsigned i = 0; i < sizeof settable / sizeof settable[0]; i++)
        if (!strcmp(name, settable[i].name)) {
            if (!radio_mode_ok(settable[i].mode, hz))
                return 0;
            ask(hz, settable[i].mode);
            return 1;
        }
    return 0;
}

static const struct tci_ops ops = {
    .get = get,
    .tune = tune,
    .mode = mode,
    .audio_count = web_audio_count,
    .audio_at = web_audio_at,
    .device = "IC-705",
    .modulations = "AM,LSB,USB,CW,NFM,WFM",
    .hz_min = 30000,
    .hz_max = 470000000,
};

/* ------------------------------------------------------------ sockets */

static void client_close(int i)
{
    if (sds[i] >= 0) {
        sl_Close(sds[i]);
        LOGI("client gone (%d)", i);
    }
    sds[i] = -1;
    clients[i].active = 0;
}

static void set_nonblocking(int sd)
{
    SlSockNonblocking_t nb = { .NonBlockingEnabled = 1 };

    sl_SetSockOpt(sd, SL_SOL_SOCKET, SL_SO_NONBLOCKING, &nb, sizeof nb);
}

static int free_client(void)
{
    for (int i = 0; i < TCI_CLIENTS; i++)
        if (sds[i] < 0)
            return i;
    return -1;
}

static void accept_one(void)
{
    SlSockAddrIn_t from;
    SlSocklen_t len = sizeof from;
    int i = free_client(), sd;
    uint32_t ip;

    if (i < 0)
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
    sds[i] = sd;
    tci_start(&clients[i], now_ms());
    ip = __builtin_bswap32(from.sin_addr.s_addr);
    LOGI("client %lu.%lu.%lu.%lu (%d)", ip >> 24 & 255, ip >> 16 & 255, ip >> 8 & 255, ip & 255, i);
}

/* ------------------------------------------------------------ the Wi-Fi task's calls */

void tci_server_config(int on)
{
    if (!on && enabled)
        tci_server_stop();
    enabled = on;
}

void tci_server_open(void)
{
    SlSockAddrIn_t a;
    int sd, r;

    if (!enabled || listen_sd >= 0 || (failed && now_ms() - failed_at < RETRY_MS))
        return;
    tci_setup(&ops);
    sd = sl_Socket(SL_AF_INET, SL_SOCK_STREAM, SL_IPPROTO_TCP);
    if (sd < 0) {
        r = sd;
        goto fail;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = SL_AF_INET;
    a.sin_port = __builtin_bswap16(TCI_PORT);       /* network order */
    a.sin_addr.s_addr = SL_INADDR_ANY;
    if ((r = sl_Bind(sd, (SlSockAddr_t *)&a, sizeof a)) < 0 || (r = sl_Listen(sd, 2)) < 0) {
        sl_Close(sd);
        goto fail;
    }
    set_nonblocking(sd);
    listen_sd = sd;
    failed = 0;
    LOGI("listening on port %d", TCI_PORT);
    return;
fail:
    if (!failed)
        LOGW("no TCI server (%d); again in %d s", r, RETRY_MS / 1000);
    failed = 1;
    failed_at = now_ms();
}

int tci_server_send(void)
{
    int left = 0;

    for (int i = 0; i < TCI_CLIENTS; i++) {
        struct tci_client *c = &clients[i];

        if (sds[i] < 0)
            continue;
        if (!tci_poll(c, now_ms())) {
            client_close(i);
            continue;
        }
        for (int k = 0; c->out_off < c->out_len; k++) {
            unsigned n = c->out_len - c->out_off;
            int r;

            if (k == 16) {
                left = 1;               /* more: again soon, the others meanwhile */
                break;
            }
            r = sl_Send(sds[i], c->out + c->out_off, (_i16)(n < SEGMENT ? n : SEGMENT), 0);
            if (r == SL_ERROR_BSD_EAGAIN || r == SL_ERROR_BSD_ENOBUFS) {
                left = 1;
                break;
            }
            if (r < 0) {
                client_close(i);
                break;
            }
            c->out_off += r;
        }
    }
    return left;
}

void tci_server_fds(SlFdSet_t *rd, int *nfds)
{
    if (listen_sd >= 0 && free_client() >= 0) {
        SL_SOCKET_FD_SET(listen_sd, rd);
        if (listen_sd + 1 > *nfds)
            *nfds = listen_sd + 1;
    }
    for (int i = 0; i < TCI_CLIENTS; i++)
        if (sds[i] >= 0) {
            SL_SOCKET_FD_SET(sds[i], rd);
            if (sds[i] + 1 > *nfds)
                *nfds = sds[i] + 1;
        }
}

void tci_server_reads(SlFdSet_t *rd)
{
    if (listen_sd >= 0 && (!rd || SL_SOCKET_FD_ISSET(listen_sd, rd)))
        accept_one();
    for (int i = 0; i < TCI_CLIENTS; i++)
        for (int k = 0; k < 4 && sds[i] >= 0 && (!rd || SL_SOCKET_FD_ISSET(sds[i], rd)); k++) {
            int r = sl_Recv(sds[i], seg, sizeof seg, 0);

            if (r == SL_ERROR_BSD_EAGAIN)
                break;
            if (r <= 0 || !tci_input(&clients[i], seg, (unsigned)r, now_ms())) {
                /* what it was answered (a close frame) goes first, if it will */
                if (r > 0 && clients[i].out_off < clients[i].out_len)
                    sl_Send(sds[i], clients[i].out + clients[i].out_off,
                            (_i16)(clients[i].out_len - clients[i].out_off), 0);
                client_close(i);
                break;
            }
            if (r < (int)sizeof seg)
                break;                  /* all there was */
        }
}

void tci_server_stop(void)
{
    for (int i = 0; i < TCI_CLIENTS; i++)
        client_close(i);
    if (listen_sd >= 0) {
        sl_Close(listen_sd);
        listen_sd = -1;
        LOGI("server closed");
    }
    failed = 0;
}

void tci_server_lost(void)
{
    for (int i = 0; i < TCI_CLIENTS; i++) {
        sds[i] = -1;                    /* the module stopped: its sockets with it */
        clients[i].active = 0;
    }
    listen_sd = -1;
    failed = 0;
}

int tci_server_clients(void)
{
    int n = 0;

    for (int i = 0; i < TCI_CLIENTS; i++)
        n += sds[i] >= 0;
    return n;
}

int tci_server_listeners(void)
{
    int n = 0;

    for (int i = 0; i < TCI_CLIENTS; i++)
        n += sds[i] >= 0 && clients[i].audio;
    return n;
}

int tci_server_listening(void)
{
    return listen_sd >= 0;
}
