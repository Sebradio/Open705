/* The digital voice call being received (call_rx.h). call_rx_word() and
 * call_rx_poll() run in the dsp task (scope_poll()); call_rx_get() and
 * call_rx_ended() in the gui task: the call is copied under a sequence
 * count, which is odd while it changes. */
#include "call_rx.h"
#include "lib.h"

#define ALIVE_MS 1500           /* no word of the call for this: over (the
                                   DSP says CI_ALIVE every 0.5 s) */
#define ENDED_N 8               /* ended calls kept for the UI */

/* callinfo.h's types */
#define CI_ALIVE 1
#define CI_END   2
#define CI_IDS   3
#define CI_TEXT  4
#define CI_FRAME 5              /* a voice frame: codec, its bytes */

/* the vocoders' hook for CI_FRAME (the app's voc_cmd.c sets it) */
void (*call_rx_frame)(int codec, const uint8_t *b, int n);

struct call_rx_stats call_rx_stats;

static struct call now_call;
static volatile uint32_t seq = 2;       /* odd: now_call is being changed */
static uint32_t clock_ms;

static struct call ended[ENDED_N];
static volatile uint32_t ended_wr, ended_rd;

/* the message being gathered */
static uint8_t msg[64];
static int msg_words = -1;      /* words of it so far; -1: waiting for a first one */

static void begin_change(void)
{
    seq++;
    __asm__ volatile("dmb" ::: "memory");
}

static void end_change(void)
{
    __asm__ volatile("dmb" ::: "memory");
    seq++;
}

static void finish(void)
{
    if (!now_call.active)
        return;
    now_call.active = 0;
    if (ended_wr - ended_rd < ENDED_N) {
        ended[ended_wr % ENDED_N] = now_call;
        __asm__ volatile("dmb" ::: "memory");
        ended_wr++;
    }
}

/* a call of @mode goes on (or begins) */
static void alive(int mode)
{
    if (now_call.active && now_call.mode != mode)
        finish();
    if (!now_call.active) {
        memset(&now_call, 0, sizeof now_call);
        now_call.active = 1;
        now_call.mode = mode;
        now_call.start_ms = clock_ms;
        call_rx_stats.calls++;
    }
    now_call.last_ms = clock_ms;
}

static void message(const uint8_t *p, int n, int type)
{
    if (type == CI_FRAME) {             /* not the call's: to the vocoder */
        if (n >= 2 && call_rx_frame)
            call_rx_frame(p[0], p + 1, n - 1);
        return;
    }
    begin_change();
    switch (type) {
    case CI_ALIVE:
        if (n >= 1)
            alive(p[0]);
        break;
    case CI_END:
        if (n >= 1 && now_call.active && now_call.mode == p[0])
            finish();
        break;
    case CI_IDS:
        if (n >= 10) {
            alive(p[0]);
            now_call.have_ids = 1;
            now_call.flags = p[1];
            now_call.src = (uint32_t)p[2] << 16 | p[3] << 8 | p[4];
            now_call.dst = (uint32_t)p[5] << 16 | p[6] << 8 | p[7];
            now_call.x1 = p[8];
            now_call.x2 = p[9];
        }
        break;
    case CI_TEXT:
        if (n >= 2 && p[1] > 0 && p[1] < CALL_T_N) {
            int len = n - 2 > CALL_TEXT_MAX ? CALL_TEXT_MAX : n - 2;
            char *t = now_call.text[p[1]];

            alive(p[0]);
            memcpy(t, p + 2, len);
            t[len] = 0;
        }
        break;
    }
    end_change();
}

void call_rx_word(uint32_t w)
{
    int idx = (int)(w >> 24 & 0x1F);

    call_rx_stats.words++;
    if (idx == 0) {
        if (msg_words > 0)
            call_rx_stats.lost++;       /* the last one broke off */
        msg_words = 0;
    } else if (msg_words != idx) {
        if (msg_words >= 0)
            call_rx_stats.lost++;
        msg_words = -1;
        return;
    }
    if (2 * msg_words + 1 >= (int)sizeof msg) {
        msg_words = -1;
        return;
    }
    msg[2 * msg_words] = (uint8_t)(w >> 16);
    msg[2 * msg_words + 1] = (uint8_t)(w >> 8);
    msg_words++;
    /* whole: n, type, n bytes, the check */
    int n = msg[0];
    if (2 * msg_words < n + 3)
        return;
    uint8_t sum = 0;
    for (int i = 0; i < n + 2; i++)
        sum += msg[i];
    msg_words = -1;
    if ((uint8_t)(sum ^ 0xA5) != msg[n + 2]) {
        call_rx_stats.bad++;
        return;
    }
    call_rx_stats.messages++;
    message(msg + 2, n, msg[1]);
}

/* Messages from the ARM's own receivers (modes/m17.c: another task),
 * handled in call_rx_poll() by the task that handles the DSP's: one
 * writer, one reader. */
#define POST_N 8
static struct {
    uint8_t type, n;
    uint8_t p[POST_MAX];
} posted[POST_N];
static volatile uint32_t post_wr, post_rd;

int call_rx_post(int type, const uint8_t *p, int n)
{
    if (post_wr - post_rd >= POST_N || n > POST_MAX)
        return 0;
    posted[post_wr % POST_N].type = (uint8_t)type;
    posted[post_wr % POST_N].n = (uint8_t)n;
    memcpy(posted[post_wr % POST_N].p, p, (unsigned)n);
    __asm__ volatile("dmb" ::: "memory");
    post_wr++;
    return 1;
}

void call_rx_poll(uint32_t now_ms)
{
    clock_ms = now_ms;
    while (post_rd != post_wr) {
        __asm__ volatile("dmb" ::: "memory");
        message(posted[post_rd % POST_N].p, posted[post_rd % POST_N].n, posted[post_rd % POST_N].type);
        __asm__ volatile("dmb" ::: "memory");
        post_rd++;
    }
    if (now_call.active && now_ms - now_call.last_ms > ALIVE_MS) {
        begin_change();
        finish();
        end_change();
    }
}

int call_rx_active(void)
{
    return now_call.active;
}

void call_rx_clear(void)
{
    begin_change();
    if (now_call.active)
        finish();
    memset(&now_call, 0, sizeof now_call);
    end_change();
}

uint32_t call_rx_get(struct call *out)
{
    uint32_t s = seq;

    /* no waiting: the dsp task may be the one interrupted mid-change */
    if (s & 1)
        return 0;
    __asm__ volatile("dmb" ::: "memory");
    *out = now_call;
    __asm__ volatile("dmb" ::: "memory");
    return seq == s ? s : 0;
}

int call_rx_ended(struct call *out)
{
    if (ended_rd == ended_wr)
        return 0;
    __asm__ volatile("dmb" ::: "memory");
    *out = ended[ended_rd % ENDED_N];
    __asm__ volatile("dmb" ::: "memory");
    ended_rd++;
    return 1;
}
