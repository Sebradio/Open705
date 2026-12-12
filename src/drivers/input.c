/* Every input of the radio as one kind of event: the front-panel keys, the
 * knobs' push switches and the microphone's keys (keys.c), the main dial
 * and the knobs (dials.c), the touch panel (touch.c).
 *
 * When input_get() has nothing left it reads them all once, in that order,
 * into a small queue. Keys come from each frame the sub-CPU sends, so a
 * press and release inside one round are both kept. */
#define LOG_TAG "input"
#include "dials.h"
#include "input.h"
#include "keys.h"
#include "log.h"
#include "sublink.h"
#include "touch.h"

#define QUEUE 32
#define LIFTED 5                        /* rounds in a row not pressed: up */

static struct input_event queue[QUEUE];
static int head, count;

static void put(int type, int id, int value, unsigned x, unsigned y)
{
    struct input_event *e;

    if (count == QUEUE)                 /* full: the oldest goes */
        head = (head + 1) % QUEUE, count--;
    e = &queue[(head + count++) % QUEUE];
    e->type = type, e->id = id, e->value = value, e->x = x, e->y = y;
}

void input_start(void)
{
    dials_start();
    touch_start();
    LOGI("touch calibration: %s", touch_calibrate() ? "the radio's, from the EEPROM"
                                                          : "the stock defaults");
}

static void read_keys(void)
{
    int k;

    while ((k = keys_event()))
        put(INPUT_KEY, k > 0 ? k : -k, k > 0, 0, 0);
}

/* down at the first steady position, moves when it changes, up after
 * LIFTED rounds not pressed (a lifting finger reads unsteady first) */
static void read_touch(void)
{
    static unsigned at_x, at_y, lifted;
    static int down;
    unsigned raw_x, raw_y, x, y;
    int t = touch_read(&raw_x, &raw_y);

    lifted = t == TOUCH_NONE ? lifted + 1 : 0;
    if (t == TOUCH_AT) {
        touch_pixel(raw_x, raw_y, &x, &y);
        if (!down)                      /* the raw values too, to check the mapping */
            LOGD("touch raw %u %u -> %u, %u", raw_x, raw_y, x, y);
        if (!down || x != at_x || y != at_y)
            put(INPUT_TOUCH, down ? TOUCH_MOVE : TOUCH_DOWN, 0, x, y);
        at_x = x, at_y = y, down = 1;
    } else if (down && lifted >= LIFTED) {
        put(INPUT_TOUCH, TOUCH_UP, 0, at_x, at_y);
        down = 0;
    }
}

static void read_all(void)
{
    keys_mic_sample();
    read_keys();
    while (sublink_poll())
        read_keys();
    for (int d = 0; d < DIAL_COUNT; d++) {
        int n = dials_take(d);

        if (n)
            put(INPUT_DIAL, d, n, 0, 0);
    }
    read_touch();
}

int input_get(struct input_event *e)
{
    if (!count)
        read_all();
    if (!count)
        return 0;
    *e = queue[head];
    head = (head + 1) % QUEUE, count--;
    return 1;
}

const char *input_name(const struct input_event *e)
{
    static const char *const touch[] = { "TOUCH down", "TOUCH move", "TOUCH up" };

    switch (e->type) {
    case INPUT_KEY:   return key_name(e->id);
    case INPUT_DIAL:  return dial_name(e->id);
    case INPUT_TOUCH: return e->id <= TOUCH_UP ? touch[e->id] : "?";
    }
    return "?";
}
