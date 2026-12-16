/* The status bar: the supply voltage on the left; the GPS, Wi-Fi and
 * Bluetooth icons in the middle and the USB and SD card ones before the
 * clock (local time, no label) on the right, as the stock screen places
 * its icons. The icons are shapes drawn when their object is drawn; a
 * state change only invalidates it. */
#include "status_bar.h"
#include "theme.h"

enum icon { I_GPS, I_WIFI, I_BT, I_USB, I_SD, I_COUNT };

/* each icon's box: x on the bar, width (all 18 high, from y 2) */
static const struct { int x, w; } boxes[I_COUNT] = {
    [I_GPS] = { 202, 16 }, [I_WIFI] = { 222, 18 }, [I_BT] = { 244, 10 },
    [I_USB] = { 380, 12 }, [I_SD] = { 396, 12 },
};

struct bar {
    lv_obj_t *icon[I_COUNT], *volts, *clock, *tx;
    struct ui_status shown;             /* what the icons draw from */
    bool first;
};

/* ---------------------------------------------------------- the icons */

/* Drawing state for the helpers below: the layer, the icon's top left corner
 * and the colour. Only one icon is drawn at a time (in the LVGL task). */
static lv_layer_t *ilayer;
static int ix, iy;
static lv_color_t icol;

/* a line @w wide; @round: round ends, else square (a rotated box) */
static void ln(int x1, int y1, int x2, int y2, int w, int round)
{
    lv_draw_line_dsc_t d;

    lv_draw_line_dsc_init(&d);
    d.color = icol;
    d.width = w;
    d.round_start = d.round_end = round;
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

static void triangle(int x0, int y0, int x1, int y1, int x2, int y2)
{
    lv_draw_triangle_dsc_t d;

    lv_draw_triangle_dsc_init(&d);
    d.bg_color = icol;
    d.p[0].x = ix + x0, d.p[0].y = iy + y0;
    d.p[1].x = ix + x1, d.p[1].y = iy + y1;
    d.p[2].x = ix + x2, d.p[2].y = iy + y2;
    lv_draw_triangle(ilayer, &d);
}

static void draw(enum icon which, const struct ui_status *s)
{
    static const uint32_t gps_c[] = { UI_FAINT, UI_AMBER, UI_GREEN };
    static const uint32_t wifi_c[] = { UI_FAINT, UI_AMBER, UI_GREEN, UI_RED };
    static const uint32_t bt_c[] = { UI_FAINT, UI_AMBER, UI_GREEN };
    static const uint32_t usb_c[] = { UI_FAINT, UI_AMBER, UI_GREEN };
    static const uint32_t sd_c[] = { UI_FAINT, UI_GREEN, UI_AMBER, UI_RED };

    switch (which) {
    case I_GPS:                         /* stock's satellite: two panels, the body, the dish */
        icol = ui_c(gps_c[s->gps]);
        ln(2, 3, 5, 6, 4, 0);
        ln(7, 11, 10, 8, 4, 0);
        ln(12, 13, 15, 16, 4, 0);
        triangle(1, 13, 5, 17, 6, 11);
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
    case I_BT:                          /* the Bluetooth rune */
        icol = ui_c(bt_c[s->bt]);
        ln(2, 6, 8, 12, 2, 1);
        ln(8, 12, 5, 15, 2, 1);
        ln(5, 15, 5, 3, 2, 1);
        ln(5, 3, 8, 6, 2, 1);
        ln(8, 6, 2, 12, 2, 1);
        break;
    case I_USB:                         /* the USB trident */
        icol = ui_c(usb_c[s->usb]);
        ln(6, 2, 6, 16, 2, 1);
        ln(6, 2, 3, 5, 2, 1);
        ln(6, 2, 9, 5, 2, 1);
        ln(6, 13, 2, 10, 2, 1);
        ln(2, 10, 2, 8, 2, 1);
        ln(6, 11, 10, 8, 2, 1);
        dot(9, 6, 3, 3);
        break;
    case I_SD:                          /* a card with a clipped corner and contacts */
        icol = ui_c(sd_c[s->sd]);
        ln(1, 16, 11, 16, 2, 1);
        ln(11, 16, 11, 2, 2, 1);
        ln(11, 2, 5, 2, 2, 1);
        ln(5, 2, 1, 6, 2, 1);
        ln(1, 6, 1, 16, 2, 1);
        ln(5, 6, 5, 8, 2, 1);
        ln(8, 6, 8, 8, 2, 1);
        break;
    default:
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
    b->tx = ui_box(o, 4, 2, 30, 18);    /* "TX": a red frame, red letters */
    lv_obj_set_style_radius(b->tx, 2, 0);
    lv_obj_set_style_border_width(b->tx, 2, 0);
    lv_obj_set_style_border_color(b->tx, ui_c(UI_RED), 0);
    lv_obj_center(ui_text(b->tx, &ui_font_bold_16, UI_RED, "TX"));
    lv_obj_add_flag(b->tx, LV_OBJ_FLAG_HIDDEN);
    b->volts = ui_text(o, &ui_font_semi_14, UI_GREEN, "--.-V");
    lv_obj_set_pos(b->volts, 40, 2);
    b->clock = ui_text(o, &ui_font_bold_16, UI_FG, "--:--");
    lv_obj_align(b->clock, LV_ALIGN_TOP_RIGHT, -6, 1);
    for (int i = 0; i < I_COUNT; i++) {
        b->icon[i] = ui_box(o, boxes[i].x, 2, boxes[i].w, 18);
        lv_obj_add_event_cb(b->icon[i], on_icon_draw, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)i);
    }
    b->first = true;
    return o;
}

void ui_status_bar_set(lv_obj_t *o, const struct ui_status *s)
{
    struct bar *b = lv_obj_get_user_data(o);
    struct ui_status *was = &b->shown;

    if (b->first || s->tx != was->tx) {
        if (s->tx)
            lv_obj_remove_flag(b->tx, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(b->tx, LV_OBJ_FLAG_HIDDEN);
    }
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
    if (b->first || s->bt != was->bt)
        lv_obj_invalidate(b->icon[I_BT]);
    if (b->first || s->usb != was->usb)
        lv_obj_invalidate(b->icon[I_USB]);
    if (b->first || s->sd != was->sd)
        lv_obj_invalidate(b->icon[I_SD]);
    *was = *s;
    b->first = false;
}
