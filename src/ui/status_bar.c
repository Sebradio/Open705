/* The status bar: a row of chips on the left; on the right four state icons
 * (GPS, Wi-Fi, USB, SD card), the supply voltage and the clock (local time, no
 * label: as on the stock screen). The chips are laid out again (left to right,
 * each as wide as its text) whenever a tag's text changes. The icons are
 * shapes drawn when the object is drawn; a state change only invalidates it. */
#include "chip.h"
#include "status_bar.h"
#include "theme.h"

#define GAP 3

struct bar {
    lv_obj_t *vfo, *tag[UI_TAG_COUNT];
    lv_obj_t *icon[4], *volts, *clock;
    struct ui_status shown;
    bool first;
};

enum icon { I_GPS, I_WIFI, I_USB, I_SD };

/* ---------------------------------------------------------- the icons */

/* Drawing state for the helpers below: the layer, the icon's top left corner
 * and the colour. Only one icon is drawn at a time (in the LVGL task). */
static lv_layer_t *ilayer;
static int ix, iy;
static lv_color_t icol;

static void ln(int x1, int y1, int x2, int y2)
{
    lv_draw_line_dsc_t d;

    lv_draw_line_dsc_init(&d);
    d.color = icol;
    d.width = 2;
    d.round_start = d.round_end = 1;
    d.p1.x = ix + x1;
    d.p1.y = iy + y1;
    d.p2.x = ix + x2;
    d.p2.y = iy + y2;
    lv_draw_line(ilayer, &d);
}

static void dot(int x, int y, int w, int h)
{
    lv_draw_rect_dsc_t d;
    lv_area_t a = { ix + x, iy + y, ix + x + w - 1, iy + y + h - 1 };

    lv_draw_rect_dsc_init(&d);
    d.radius = 1;
    d.bg_color = icol;
    lv_draw_rect(ilayer, &d, &a);
}

static void arc(int cx, int cy, int r, int a0, int a1)
{
    lv_draw_arc_dsc_t d;

    lv_draw_arc_dsc_init(&d);
    d.color = icol;
    d.width = 2;
    d.center.x = ix + cx;
    d.center.y = iy + cy;
    d.radius = r;
    d.start_angle = a0;                 /* degrees, clockwise from 3 o'clock */
    d.end_angle = a1;
    d.rounded = 1;
    lv_draw_arc(ilayer, &d);
}

/* Each icon fits a 12 x 18 box (Wi-Fi: 18 x 18) */
static void draw(enum icon which, const struct ui_status *s)
{
    static const uint32_t gps_c[] = { UI_FAINT, UI_AMBER, UI_GREEN };
    static const uint32_t wifi_c[] = { UI_FAINT, UI_AMBER, UI_GREEN, UI_RED };
    static const uint32_t usb_c[] = { UI_FAINT, UI_AMBER, UI_GREEN };
    static const uint32_t sd_c[] = { UI_FAINT, UI_GREEN, UI_AMBER, UI_RED };

    switch (which) {
    case I_GPS:                         /* a map pin */
        icol = ui_c(gps_c[s->gps]);
        arc(6, 7, 4, 0, 360);
        ln(2, 9, 6, 15);
        ln(10, 9, 6, 15);
        break;
    case I_WIFI: {                      /* a dot and three arcs; the missing bars faint */
        int lit = s->wifi == UI_WIFI_CONNECTED ? s->wifi_bars : 3;

        icol = ui_c(wifi_c[s->wifi]);
        dot(8, 13, 3, 3);
        for (int i = 0; i < 3; i++) {
            if (i == lit)
                icol = ui_c(UI_FAINT);
            arc(9, 15, 4 + 4 * i, 225, 315);
        }
        break;
    }
    case I_USB:                         /* the USB trident */
        icol = ui_c(usb_c[s->usb]);
        ln(6, 2, 6, 16);
        ln(6, 2, 3, 5);
        ln(6, 2, 9, 5);
        ln(6, 13, 2, 10);
        ln(2, 10, 2, 8);
        ln(6, 11, 10, 8);
        dot(9, 6, 3, 3);
        break;
    case I_SD:                          /* a card with a clipped corner and contacts */
        icol = ui_c(sd_c[s->sd]);
        ln(1, 16, 11, 16);
        ln(11, 16, 11, 2);
        ln(11, 2, 5, 2);
        ln(5, 2, 1, 6);
        ln(1, 6, 1, 16);
        ln(5, 6, 5, 8);
        ln(8, 6, 8, 8);
        break;
    }
}

static void on_icon_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    struct bar *b = lv_obj_get_user_data(lv_obj_get_parent(o));
    lv_area_t a;

    lv_obj_get_coords(o, &a);
    ilayer = lv_event_get_layer(e);
    ix = a.x1;
    iy = a.y1;
    draw((enum icon)(intptr_t)lv_event_get_user_data(e), &b->shown);
}

/* ---------------------------------------------------------- the bar */

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

lv_obj_t *ui_status_bar_create(lv_obj_t *parent)
{
    lv_obj_t *o = ui_box(parent, 0, 0, LV_HOR_RES, UI_STATUS_HEIGHT);
    struct bar *b = lv_malloc_zeroed(sizeof *b);

    lv_obj_set_user_data(o, b);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, b);
    b->vfo = ui_chip_create(o, &ui_font_semi_12, 4, 2, 0, 18, "VFO A");
    ui_chip_set_look(b->vfo, UI_CHIP_CYAN);
    for (int i = 0; i < UI_TAG_COUNT; i++)
        b->tag[i] = ui_chip_create(o, &ui_font_semi_12, 0, 2, 0, 18, "");
    b->clock = ui_text(o, &ui_font_semi_14, UI_FG, "--:--");
    lv_obj_align(b->clock, LV_ALIGN_TOP_RIGHT, -4, 2);
    b->volts = ui_text(o, &ui_font_semi_14, UI_GREEN, "--.-V");
    lv_obj_align(b->volts, LV_ALIGN_TOP_RIGHT, -52, 2);
    /* right to left: SD, USB, Wi-Fi, GPS, ending left of the voltage */
    for (int i = 3, right = -93; i >= 0; i--) {
        int w = i == I_WIFI ? 18 : 12;

        b->icon[i] = ui_box(o, 0, 0, w, 18);
        lv_obj_align(b->icon[i], LV_ALIGN_TOP_RIGHT, right, 2);
        lv_obj_add_event_cb(b->icon[i], on_icon_draw, LV_EVENT_DRAW_MAIN_END,
                            (void *)(intptr_t)i);
        right -= w + 3;
    }
    b->first = true;
    return o;
}

/* the chips left to right, each after the last */
static void layout(struct bar *b)
{
    int x;

    lv_obj_update_layout(b->vfo);
    x = 4 + lv_obj_get_width(b->vfo) + GAP;
    for (int i = 0; i < UI_TAG_COUNT; i++) {
        lv_obj_update_layout(b->tag[i]);
        lv_obj_set_x(b->tag[i], x);
        x += lv_obj_get_width(b->tag[i]) + GAP;
    }
}

void ui_status_bar_set(lv_obj_t *o, const struct ui_status *s)
{
    struct bar *b = lv_obj_get_user_data(o);
    struct ui_status *was = &b->shown;
    bool relayout = b->first;
    char text[16];

    if (b->first || s->vfo != was->vfo || s->memory != was->memory) {
        if (s->vfo)
            lv_snprintf(text, sizeof text, "VFO %c", s->vfo);
        else
            lv_snprintf(text, sizeof text, "MEM %u", s->memory);
        ui_chip_set_text(b->vfo, text);
        relayout = true;
    }
    for (int i = 0; i < UI_TAG_COUNT; i++) {
        const char *t = s->tag[i] ? s->tag[i] : "";

        if (b->first || lv_strcmp(lv_label_get_text(b->tag[i]), t)) {
            lv_label_set_text(b->tag[i], t);
            relayout = true;
        }
        if (b->first || s->on[i] != was->on[i])
            ui_chip_set_look(b->tag[i], s->on[i] ? UI_CHIP_ON : UI_CHIP_OFF);
    }
    if (relayout)
        layout(b);
    if (b->first || s->volts_x10 != was->volts_x10) {
        if (s->volts_x10 < 0)
            lv_label_set_text(b->volts, "--.-V");
        else
            lv_label_set_text_fmt(b->volts, "%d.%dV", s->volts_x10 / 10, s->volts_x10 % 10);
    }
    if (b->first || s->minutes != was->minutes) {
        if (s->minutes < 0)
            lv_label_set_text(b->clock, "--:--");
        else
            lv_label_set_text_fmt(b->clock, "%02d:%02d", s->minutes / 60 % 24, s->minutes % 60);
    }
    if (b->first || s->gps != was->gps)
        lv_obj_invalidate(b->icon[I_GPS]);
    if (b->first || s->wifi != was->wifi || s->wifi_bars != was->wifi_bars)
        lv_obj_invalidate(b->icon[I_WIFI]);
    if (b->first || s->usb != was->usb)
        lv_obj_invalidate(b->icon[I_USB]);
    if (b->first || s->sd != was->sd)
        lv_obj_invalidate(b->icon[I_SD]);
    *was = *s;                          /* what the icons draw from */
    b->first = false;
}
