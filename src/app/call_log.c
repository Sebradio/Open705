/* The RX HISTORY (call_log.h).
 *
 * The file: a 16-byte header, then the entries, newest first, as struct
 * call_entry is in memory:
 *
 *   0  "IC705LOG"
 *   8  u16 version (1), u16 entries
 *  12  u32 CRC-32 of the entries
 *
 * A file of another version or size, or a bad CRC, is ignored (and
 * replaced at the next write). */
#define LOG_TAG "log"
#include "FreeRTOS.h"
#include "task.h"
#include "call_log.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "settings.h"

#define VERSION    1
#define HEADER     16
#define DATE       0x5B87               /* 2025-12-07: no clock yet */
#define SAVE_DELAY pdMS_TO_TICKS(10000) /* calls come in runs: write after a quiet while */

static struct call_entry list[CALL_LOG_N];     /* newest first */
static int n;
static uint32_t seq = 1;
static int dirty;                       /* changed since the last write */
static TickType_t changed;
static int loaded;                      /* the card was read: writing may begin */

/* the file, built here from a copy of the list (the GUI goes on meanwhile) */
static uint8_t file[HEADER + sizeof list] __attribute__((aligned(4)));

static void put_le(uint8_t *p, uint32_t v, int k)
{
    for (int i = 0; i < k; i++, v >>= 8)
        p[i] = v;
}

static uint32_t le(const uint8_t *p, int k)
{
    uint32_t v = 0;

    while (k--)
        v = v << 8 | p[k];
    return v;
}

static void touched(void)               /* inside the critical section */
{
    seq++;
    dirty = 1;
    changed = xTaskGetTickCount();
}

void call_log_make(const struct call *c, uint32_t hz, int sig_db, struct call_entry *out)
{
    struct call_entry e;
    struct settings s;
    uint32_t len = (c->last_ms - c->start_ms + 500) / 1000;

    settings_get(&s);
    memset(&e, 0, sizeof e);
    e.start = s.starts;
    e.at_s = c->start_ms / 1000;
    e.hz = hz;
    e.src = c->src;
    e.dst = c->dst;
    e.len_s = len > 0xFFFF ? 0xFFFF : len;
    e.mode = c->mode;
    e.flags = c->flags;
    e.have_ids = c->have_ids;
    e.sig_db = sig_db < -128 ? -128 : sig_db > 127 ? 127 : sig_db;
    e.x1 = c->x1;
    e.x2 = c->x2;
    memcpy(e.text, c->text, sizeof e.text);
    *out = e;
}

void call_log_add(const struct call_entry *e)
{
    taskENTER_CRITICAL();
    memmove(&list[1], &list[0], (CALL_LOG_N - 1) * sizeof list[0]);
    list[0] = *e;
    if (n < CALL_LOG_N)
        n++;
    touched();
    taskEXIT_CRITICAL();
}

int call_log_count(void)
{
    return n;
}

int call_log_get(int i, struct call_entry *out)
{
    int ok;

    taskENTER_CRITICAL();
    ok = i >= 0 && i < n;
    if (ok)
        *out = list[i];
    taskEXIT_CRITICAL();
    return ok;
}

void call_log_clear(void)
{
    taskENTER_CRITICAL();
    n = 0;
    touched();
    taskEXIT_CRITICAL();
}

uint32_t call_log_seq(void)
{
    return seq;
}

/* The file's entries go after those heard since the start (they are
 * older), as many as there is room for. */
void call_log_load(void)
{
    uint32_t cluster, size, k;
    int room;

    loaded = 1;
    if (fat_find_in(ic705_dir, CALL_LOG_FILE, 0, &cluster, &size) || size < HEADER ||
        size > sizeof file || fat_load(cluster, size, file, sizeof file))
        return;
    k = le(file + 10, 2);
    if (memcmp(file, "IC705LOG", 8) || le(file + 8, 2) != VERSION || k > CALL_LOG_N ||
        size != HEADER + k * sizeof list[0] || crc32(file + HEADER, k * sizeof list[0]) != le(file + 12, 4)) {
        LOGW("%s: not ours, or damaged: replaced at the next call", CALL_LOG_FILE);
        return;
    }
    taskENTER_CRITICAL();
    room = CALL_LOG_N - n;
    if ((int)k > room)
        k = room;
    memcpy(&list[n], file + HEADER, k * sizeof list[0]);
    n += k;
    seq++;
    taskEXIT_CRITICAL();
    LOGI("%s: %lu calls", CALL_LOG_FILE, (unsigned long)k);
}

void call_log_poll(void)
{
    uint32_t k;
    int r;

    if (!loaded || !dirty || xTaskGetTickCount() - changed < SAVE_DELAY)
        return;
    taskENTER_CRITICAL();
    k = n;
    memcpy(file + HEADER, list, k * sizeof list[0]);
    dirty = 0;                          /* a change from here on writes again */
    taskEXIT_CRITICAL();
    memcpy(file, "IC705LOG", 8);
    put_le(file + 8, VERSION, 2);
    put_le(file + 10, k, 2);
    put_le(file + 12, crc32(file + HEADER, k * sizeof list[0]), 4);
    if ((r = fat_write(ic705_dir, CALL_LOG_FILE, file, HEADER + k * sizeof list[0], DATE, 0))) {
        LOGW("%s: %s", CALL_LOG_FILE, error_name(r));
        taskENTER_CRITICAL();
        touched();                      /* again in a while */
        taskEXIT_CRITICAL();
    }
}
