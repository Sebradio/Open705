/* A program's own settings on the card, never in the radio's EEPROM
 * (docs/card.md, Settings). Two files of one layout, written in turn:
 *
 *   0   "IC705SET"
 *   8   u16 version     of the layout
 *   10  u16 size        of the data after the header
 *   12  u32 count       saves so far; the higher one wins
 *   16  u32 crc32       of the data
 *   20  data            struct settings
 *
 * Saved when the program stops, and SETTINGS_SAVE_DELAY_MS after the last
 * change (a knob turned): a few writes, not one a step, to spare the card. */
#define LOG_TAG "set"
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "settings.h"

#define VERSION 1
#define HEADER  20
#define DATE    0x5B87                  /* 2025-12-07: no clock yet */

static const char *const names[2] = { "SETTINGS.BIN", "SETTINGS.BAK" };

static struct settings now = {
    .starts = 0,
    .bt_af = 0x33,                      /* stock's (its 52808033 at the start) */
};
static int loaded;                      /* the card was read: saving is possible */
static int from = -1;                   /* names[] it came from; -1 the defaults */
static uint32_t counts[2];              /* each file's count, 0 if none or bad */
static uint8_t buf[512] __attribute__((aligned(4)));   /* one file */
static int dirty;                       /* changed since the last save */
static TickType_t changed;              /* when, the last time */

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;

    while (n--)
        v = v << 8 | p[n];
    return v;
}

static void put_le(uint8_t *p, uint32_t v, int n)
{
    for (int i = 0; i < n; i++, v >>= 8)
        p[i] = v;
}

/* names[i] into buf, its data size; -1 if missing or not good */
static int read_file(int i)
{
    uint32_t cluster, size, n;

    if (fat_find_in(ic705_dir, names[i], 0, &cluster, &size) || size < HEADER ||
        size > sizeof buf || fat_load(cluster, size, buf, sizeof buf))
        return -1;
    n = le(buf + 10, 2);
    if (memcmp(buf, "IC705SET", 8) || HEADER + n != size ||
        crc32(buf + HEADER, n) != le(buf + 16, 4))
        return -1;
    return n;
}

void settings_load(void)
{
    struct settings s = now;            /* the defaults under what is read */
    int n;

    if (!ic705_dir)
        return;
    loaded = 1;
    for (int i = 0; i < 2; i++)
        counts[i] = read_file(i) >= 0 ? le(buf + 12, 4) : 0;
    if (counts[0] || counts[1]) {
        from = counts[1] > counts[0];
        n = read_file(from);
        memcpy(&s, buf + HEADER, n < (int)sizeof s ? n : (int)sizeof s);
    }
    s.starts++;
    settings_set(&s);
    dirty = 0;                          /* a start alone is not worth a write */
}

int settings_save(void)
{
    int to = counts[1] < counts[0];     /* the older one */
    uint32_t count = (counts[to ^ 1] > counts[to] ? counts[to ^ 1] : counts[to]) + 1;
    struct settings s;
    int r;

    if (!loaded)
        return E_NOCARD;
    taskENTER_CRITICAL();
    s = now;
    dirty = 0;                          /* a change from here on saves again */
    taskEXIT_CRITICAL();
    memcpy(buf, "IC705SET", 8);
    put_le(buf + 8, VERSION, 2);
    put_le(buf + 10, sizeof s, 2);
    put_le(buf + 12, count, 4);
    memcpy(buf + HEADER, &s, sizeof s);
    put_le(buf + 16, crc32(buf + HEADER, sizeof s), 4);
    if ((r = fat_write(ic705_dir, names[to], buf, HEADER + sizeof s, DATE, 0)))
        return r;
    counts[to] = count;
    from = to;
    return 0;
}

void settings_get(struct settings *s)
{
    taskENTER_CRITICAL();
    *s = now;
    taskEXIT_CRITICAL();
}

void settings_set(const struct settings *s)
{
    taskENTER_CRITICAL();
    if (memcmp(&now, s, sizeof now)) {
        now = *s;
        dirty = 1;
        changed = xTaskGetTickCount();
    }
    taskEXIT_CRITICAL();
}

void settings_poll(void)
{
    int r;

    if (!loaded || !dirty || xTaskGetTickCount() - changed < pdMS_TO_TICKS(SETTINGS_SAVE_DELAY_MS))
        return;
    if ((r = settings_save())) {
        LOGW("not saved: %s", error_name(r));
        dirty = 0;                      /* not again and again; switching off tries once more */
    }
}

void settings_info(void)
{
    struct settings s;

    settings_get(&s);
    if (!loaded)
        say("settings: the defaults, not saved (card: %s)\n", card_info);
    else if (from < 0)
        say("settings: the defaults, no file yet; started %lu times\n", s.starts);
    else
        say("settings: %s, saved %lu times, started %lu times\n", names[from],
            counts[from], s.starts);
}
