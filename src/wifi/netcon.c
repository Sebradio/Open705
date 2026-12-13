/* The command line over the network (netcon.h): a TCP server on port
 * NETCON_PORT, one client at a time, given to the console
 * (src/remote/console.c) as its second link.
 *
 * Two tasks share it. The Wi-Fi task alone calls SimpleLink: it listens,
 * accepts, checks the password, and moves bytes between the socket and
 * two rings (netcon_poll). The remote task, which runs the console, reads
 * and writes the rings through netcon_link. Every look at a ring is made
 * with the scheduler's critical section held, copies too: a copy is at
 * most a TCP segment, a few microseconds, and a new client may then empty
 * both rings from either side safely.
 *
 * A new client takes the place of the one before. With a password set
 * (CONSOLE_PASSWORD in WIFI.TXT), the client is asked for it first and
 * the console sees nothing until it has been given; a wrong one closes
 * the connection. It goes as plain text: it keeps out a neighbour on the
 * network, not someone listening to it. */
#define LOG_TAG "netcon"
#include "FreeRTOS.h"
#include "task.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "netcon.h"
#include "nwp.h"
#include <ti/drivers/net/wifi/simplelink.h>

#define RX_SIZE   8192                  /* from the client, for the console */
#define TX_SIZE   32768                 /* from the console, for the client; both powers of 2, as the
                                         * free-running counters wrap */
#define SEGMENT   1460                  /* at most this to sl_Send or sl_Recv at once */
#define RETRY_MS  5000                  /* the server socket again after a failure */
#define FLUSH_MS  1000                  /* closing: what is left to send, at most this long */
#define SELECT_MS 20                    /* sl_Select's longest wait (TI's least: 10 ms) */

struct ring {
    uint8_t *buf;
    uint32_t size, head, tail;          /* head: written to; tail: read from; free-running */
};

static uint8_t rx_buf[RX_SIZE], tx_buf[TX_SIZE];
static struct ring rx = { .buf = rx_buf, .size = RX_SIZE }, tx = { .buf = tx_buf, .size = TX_SIZE };

static volatile unsigned session;       /* the console's: 0 none; a new number each client */
static unsigned sessions;               /* the last number given */
static volatile uint32_t client_ip;     /* for the status; 0 none */

/* the Wi-Fi task's own */
static int listen_sd = -1, client_sd = -1;
static uint32_t failed_at;              /* the server socket failed: when */
static int failed;
static int asking;                      /* the password asked for, not yet given */
static char typed[WIFI_PASS_MAX + 1];
static int typed_len;
static char password[WIFI_PASS_MAX + 1];
static int enabled;
static uint8_t seg[SEGMENT];            /* one segment, to or from the socket */

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* ------------------------------------------------------------ the rings */

static uint32_t ring_put(struct ring *r, const void *p, uint32_t n)
{
    const uint8_t *s = p;
    uint32_t room, i;

    taskENTER_CRITICAL();
    room = r->size - (r->head - r->tail);
    if (n > room)
        n = room;
    for (i = 0; i < n; i++)
        r->buf[(r->head + i) % r->size] = s[i];
    r->head += n;
    taskEXIT_CRITICAL();
    return n;
}

static uint32_t ring_get(struct ring *r, void *p, uint32_t n)
{
    uint8_t *d = p;
    uint32_t have, i;

    taskENTER_CRITICAL();
    have = r->head - r->tail;
    if (n > have)
        n = have;
    for (i = 0; i < n; i++)
        d[i] = r->buf[(r->tail + i) % r->size];
    r->tail += n;
    taskEXIT_CRITICAL();
    return n;
}

static uint32_t ring_used(struct ring *r)
{
    uint32_t n;

    taskENTER_CRITICAL();
    n = r->head - r->tail;
    taskEXIT_CRITICAL();
    return n;
}

static void ring_empty(struct ring *r)
{
    taskENTER_CRITICAL();
    r->tail = r->head;
    taskEXIT_CRITICAL();
}

/* ------------------------------------------------------------ the console's link */

static unsigned link_session(void)
{
    return session;
}

static int link_read(void *p, int n)
{
    return (int)ring_get(&rx, p, n);
}

static int link_write(const void *p, int n)
{
    int k = (int)ring_put(&tx, p, n);

    if (k)
        nwp_wake();                     /* the Wi-Fi task sends it */
    return k;
}

static void link_wait(void)
{
    vTaskDelay(1);                      /* the Wi-Fi task sends meanwhile */
}

const struct remote_link netcon_link = { link_session, link_read, link_write, link_wait };

/* ------------------------------------------------------------ the sockets */

static void say_raw(const char *s)
{
    sl_Send(client_sd, s, (_i16)strlen(s), 0);
}

/* 802.11 power save off while a client is in. With it on, the module
 * sleeps between the AP's beacons and the AP holds what comes for it
 * meanwhile: a file sent to the radio took two to three times as long.
 * The policy is not persistent (wifi.c): the module's next start is back
 * to TI's default, power save on. */
static void power_save(int on)
{
    int r = sl_WlanPolicySet(SL_WLAN_POLICY_PM,
                             on ? SL_WLAN_NORMAL_POLICY : SL_WLAN_ALWAYS_ON_POLICY, NULL, 0);

    if (r < 0)
        LOGW("power policy: %d", r);
}

static void set_nonblocking(int sd)
{
    SlSockNonblocking_t nb = { .NonBlockingEnabled = 1 };

    sl_SetSockOpt(sd, SL_SOL_SOCKET, SL_SO_NONBLOCKING, &nb, sizeof nb);
}

/* the console's session over: what it still had to say first, if @flush */
static void client_close(int flush)
{
    if (client_sd < 0)
        return;
    if (flush && session) {
        for (uint32_t t0 = now_ms(); ring_used(&tx) && now_ms() - t0 < FLUSH_MS;) {
            uint32_t n = ring_get(&tx, seg, sizeof seg);

            for (uint32_t done = 0; done < n && now_ms() - t0 < FLUSH_MS;) {
                int r = sl_Send(client_sd, seg + done, (_i16)(n - done), 0);

                if (r > 0)
                    done += r;
                else if (r == SL_ERROR_BSD_EAGAIN)
                    vTaskDelay(pdMS_TO_TICKS(5));
                else
                    break;
            }
        }
    }
    sl_Close(client_sd);
    client_sd = -1;
    power_save(1);
    session = 0;                        /* the console sees the client gone */
    client_ip = 0;
    asking = 0;
    LOGI("client gone");
}

static void server_open(void)
{
    SlSockAddrIn_t a;
    int sd, r;

    if (failed && now_ms() - failed_at < RETRY_MS)
        return;
    sd = sl_Socket(SL_AF_INET, SL_SOCK_STREAM, SL_IPPROTO_TCP);
    if (sd < 0) {
        r = sd;
        goto fail;
    }
    memset(&a, 0, sizeof a);
    a.sin_family = SL_AF_INET;
    a.sin_port = __builtin_bswap16(NETCON_PORT);    /* network order; the ARM is little-endian */
    a.sin_addr.s_addr = SL_INADDR_ANY;
    if ((r = sl_Bind(sd, (SlSockAddr_t *)&a, sizeof a)) < 0 || (r = sl_Listen(sd, 1)) < 0) {
        sl_Close(sd);
        goto fail;
    }
    set_nonblocking(sd);
    listen_sd = sd;
    failed = 0;
    LOGI("listening on port %d", NETCON_PORT);
    return;
fail:
    if (!failed)
        LOGW("no server socket (%d); again in %d s", r, RETRY_MS / 1000);
    failed = 1;
    failed_at = now_ms();
}

/* the console gets the client */
static void client_ready(void)
{
    ring_empty(&tx);                    /* nothing of an earlier client's */
    if (++sessions == 0)
        sessions = 1;
    session = sessions;                 /* the console empties rx, as a new session */
}

static void accept_client(void)
{
    SlSockAddrIn_t from;
    SlSocklen_t len = sizeof from;
    int sd = sl_Accept(listen_sd, (SlSockAddr_t *)&from, &len);

    if (sd < 0) {
        if (sd != SL_ERROR_BSD_EAGAIN) {
            LOGW("accept: %d", sd);
            sl_Close(listen_sd);        /* a new server socket next time */
            listen_sd = -1;
        }
        return;
    }
    client_close(1);                    /* a new client replaces the old */
    client_sd = sd;
    power_save(0);
    set_nonblocking(sd);
    client_ip = __builtin_bswap32(from.sin_addr.s_addr);
    ring_empty(&rx);
    LOGI("client %lu.%lu.%lu.%lu", client_ip >> 24 & 255, client_ip >> 16 & 255,
         client_ip >> 8 & 255, client_ip & 255);
    if (password[0]) {
        asking = 1;
        typed_len = 0;
        say_raw("password: ");
    } else {
        client_ready();
    }
}

/* the password's characters; the rest of @p after its line goes to the
 * console. Returns 0 if the client was sent away. */
static int check_password(const uint8_t *p, int n, int *used)
{
    int i;

    for (i = 0; i < n && asking; i++) {
        char c = p[i];

        if (c == '\r' || c == '\n') {
            typed[typed_len] = 0;
            if (strcmp(typed, password)) {
                say_raw("\r\nwrong password\r\n");
                LOGW("wrong password from the client");
                vTaskDelay(pdMS_TO_TICKS(1000));    /* not a quick next guess */
                client_close(0);
                return 0;
            }
            asking = 0;
            say_raw("\r\n");
            client_ready();
            if (c == '\r' && i + 1 < n && p[i + 1] == '\n')
                i++;
        } else if (typed_len < WIFI_PASS_MAX && c >= ' ' && c < 127) {
            typed[typed_len++] = c;
        }
    }
    *used = i;
    return 1;
}

/* from the socket into rx; 1 if something came */
static int receive(void)
{
    uint8_t *b = seg;
    uint32_t room;
    int r, used = 0;

    taskENTER_CRITICAL();
    room = rx.size - (rx.head - rx.tail);
    taskEXIT_CRITICAL();
    if (room < SEGMENT)
        return 0;                       /* the console is behind: TCP holds the rest */
    r = sl_Recv(client_sd, b, SEGMENT, 0);
    if (r == SL_ERROR_BSD_EAGAIN)
        return 0;
    if (r <= 0) {
        client_close(0);                /* closed by the client, or broken */
        return 0;
    }
    if (asking && !check_password(b, r, &used))
        return 1;
    if (r > used)
        ring_put(&rx, b + used, r - used);
    return 1;
}

/* from tx to the socket; 1 if something went */
static int send_some(void)
{
    uint8_t *b = seg;
    uint32_t n;
    int r;

    taskENTER_CRITICAL();
    n = tx.head - tx.tail;
    if (n > SEGMENT)
        n = SEGMENT;
    for (uint32_t i = 0; i < n; i++)
        b[i] = tx.buf[(tx.tail + i) % tx.size];
    taskEXIT_CRITICAL();
    if (!n)
        return 0;
    r = sl_Send(client_sd, b, (_i16)n, 0);
    if (r == SL_ERROR_BSD_EAGAIN || r == SL_ERROR_BSD_ENOBUFS)
        return 0;
    if (r < 0) {
        client_close(0);
        return 0;
    }
    taskENTER_CRITICAL();
    tx.tail += (uint32_t)r;             /* what went; tx is read by this task alone */
    taskEXIT_CRITICAL();
    return 1;
}

/* ------------------------------------------------------------ the Wi-Fi task's calls */

void netcon_config(int on, const char *pass)
{
    enabled = on;
    format(password, sizeof password, "%s", pass ? pass : "");
}

/* What the console has to say goes first, as much as the NWP takes.
 * With nothing left to send, sl_Select waits on the sockets: the NWP
 * answers it, and so wakes this task (nwp.c), as soon as a client comes
 * or data do; SELECT_MS is only how late new output from the console may
 * go out when nothing else happens. Returns 1 while serving: the select
 * was the wait, the task comes back at once. */
int netcon_poll(int have_ip)
{
    SlFdSet_t rd;
    struct SlTimeval_t tv;
    int nfds, r;

    if (!have_ip || !enabled) {
        netcon_stop();
        return 0;
    }
    if (listen_sd < 0)
        server_open();
    if (listen_sd < 0)
        return 0;
    for (int i = 0; i < 16 && client_sd >= 0 && send_some(); i++)
        ;
    if (client_sd >= 0 && ring_used(&tx))
        return 1;                       /* the NWP's buffers full: again soon */

    SL_SOCKET_FD_ZERO(&rd);
    SL_SOCKET_FD_SET(listen_sd, &rd);
    nfds = listen_sd + 1;
    if (client_sd >= 0 && rx.size - ring_used(&rx) >= SEGMENT) {
        SL_SOCKET_FD_SET(client_sd, &rd);   /* not while the console is behind */
        if (client_sd + 1 > nfds)
            nfds = client_sd + 1;
    }
    tv.tv_sec = 0;
    tv.tv_usec = SELECT_MS * 1000;      /* sl_Select changes it: set each time */
    r = sl_Select(nfds, &rd, 0, 0, &tv);
    if (r < 0) {
        LOGW("select: %d", r);
        vTaskDelay(pdMS_TO_TICKS(SELECT_MS));
        return 1;
    }
    if (r == 0)
        return 1;                       /* nothing in SELECT_MS */
    if (SL_SOCKET_FD_ISSET(listen_sd, &rd))
        accept_client();
    if (client_sd >= 0 && SL_SOCKET_FD_ISSET(client_sd, &rd))
        for (int i = 0; i < 16 && client_sd >= 0 && receive(); i++)
            ;                           /* until the socket or the ring has no more */
    return 1;
}

void netcon_stop(void)
{
    client_close(1);
    if (listen_sd >= 0) {
        sl_Close(listen_sd);
        listen_sd = -1;
        LOGI("server closed");
    }
    failed = 0;
}

void netcon_lost(void)
{
    client_sd = listen_sd = -1;         /* the module stopped: its sockets with it */
    session = 0;
    client_ip = 0;
    asking = 0;
    failed = 0;
}

int netcon_listening(void)
{
    return listen_sd >= 0;
}

uint32_t netcon_client(void)
{
    return session ? client_ip : 0;
}
