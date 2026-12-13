/* LVGL on the IC-705's LCD: LVGL renders 40 lines at a time and the flush
 * copies each finished area into the frame buffer at RAM_FB, which the LCD
 * shows (lcd_on()). The time comes from the FreeRTOS tick. */
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "lv_port.h"
#include "tiles.h"

#define DRAW_LINES 40

static uint16_t draw_buffer[LCD_W * DRAW_LINES] __attribute__((aligned(4)));
static uint32_t flush_ticks;            /* ticks() spent in flushes */

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    const uint16_t *src = (const uint16_t *)pixels;  /* LVGL's buffer, aligned */
    int width = lv_area_get_width(area);
    uint32_t t = ticks();

    for (int y = area->y1; y <= area->y2; y++) {
        volatile uint16_t *dst = &FB[y * LCD_W + area->x1];

        for (int x = 0; x < width; x++)
            dst[x] = src[x];
        src += width;
    }
    flush_ticks += ticks() - t;
    tiles_mark(area->x1, area->y1, area->x2, area->y2);    /* for the web page */
    lv_display_flush_ready(disp);
}

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* The touch panel as the app passed it on (lv_port_touch()), queued: the
 * app hands over every event that came since the last round, and a short
 * tap's down and up often come in the same round. Kept as one state, LVGL
 * saw only the up and the tap was lost (the band and mode popups hardly
 * answered, 2026-12-10). So each change of pressed / released is queued
 * and LVGL reads them one by one (continue_reading); moves only update the
 * last entry. Both sides run in the gui task. */
#define TOUCH_QUEUE 8
static struct touch_state { int pressed; int32_t x, y; } pointer, queue[TOUCH_QUEUE];
static int queued;

static void read_pointer(lv_indev_t *indev, lv_indev_data_t *data)
{
    if (queued) {
        pointer = queue[0];
        for (int i = 1; i < queued; i++)
            queue[i - 1] = queue[i];
        queued--;
    }
    data->state = pointer.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->point.x = pointer.x;
    data->point.y = pointer.y;
    data->continue_reading = queued > 0;
}

void lv_port_touch(int pressed, int x, int y)
{
    struct touch_state t = { pressed, x, y };

    if (queued && queue[queued - 1].pressed == pressed)
        queue[queued - 1] = t;          /* a move: the newest place */
    else if (queued < TOUCH_QUEUE)
        queue[queued++] = t;
    else
        queue[queued - 1] = t;          /* full: keep the newest */
}

lv_display_t *lv_port_init(void)
{
    lv_indev_t *touch;

    lv_display_t *disp;

    lv_init();
    lv_tick_set_cb(now_ms);
    disp = lv_display_create(LCD_W, LCD_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, draw_buffer, 0, sizeof draw_buffer,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush);
    touch = lv_indev_create();
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, read_pointer);
    return disp;
}

uint32_t lv_port_flush_ms(void)
{
    return flush_ticks / TICKS_PER_MS;
}
