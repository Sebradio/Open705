/* The status bar (status_bar.h): TX, the battery and the power source on
 * the left; the GPS, Wi-Fi, Bluetooth, headphones and stereo icons in the
 * middle and the USB and SD card ones before the clock (local time, no
 * label) on the right, as the stock screen places its icons. The icons
 * are shapes drawn when their object is drawn; a state change only
 * invalidates it. Each has a place of its own, empty when it is off. */
#include "status_bar.h"
#include "theme.h"

enum icon { I_GPS, I_WIFI, I_BT, I_USB, I_SD, I_BATT, I_POWER, I_PHONES, I_STEREO, I_COUNT };

/* each icon's box: x on the bar, width (all 18 high, from y 2) */
static const struct { int x, w; } boxes[I_COUNT] = {
    [I_GPS] = { 202, 16 }, [I_WIFI] = { 222, 18 }, [I_BT] = { 244, 10 },
    [I_USB] = { 380, 12 }, [I_SD] = { 396, 12 }, [I_BATT] = { 40, 52 }, [I_POWER] = { 94, 30 },
    [I_PHONES] = { 262, 19 }, [I_STEREO] = { 286, 20 },
};

/* The colours, one rule (status_bar.h): white working, grey on but not
 * yet working, 0 (nothing drawn) off; amber and red to be looked at */
#define C_OFF 0
static const uint32_t gps_c[] = { C_OFF, UI_DIM, UI_FG };
static const uint32_t wifi_c[] = { C_OFF, UI_DIM, UI_FG, UI_RED };
static const uint32_t bt_c[] = { C_OFF, UI_DIM, UI_FG };
static const uint32_t usb_c[] = { C_OFF, UI_DIM, UI_FG };
static const uint32_t sd_c[] = { C_OFF, UI_FG, UI_FG, UI_RED };

struct bar {
    lv_obj_t *icon[I_COUNT], *clock, *tx, *tx_text;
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

/* a circle, 2 wide, centre cx, cy, radius r */
static void ring(int cx, int cy, int r)
{
    arc(cx, cy, r, 0, 360);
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

/* a rounded frame, 2 wide (@fill: filled) */
static void frame(int x, int y, int w, int h, int r, int fill)
{
    lv_draw_rect_dsc_t d;
    lv_area_t a = { ix + x, iy + y, ix + x + w - 1, iy + y + h - 1 };

    lv_draw_rect_dsc_init(&d);
    d.radius = r;
    d.bg_opa = fill ? LV_OPA_COVER : LV_OPA_TRANSP;
    d.bg_color = icol;
    d.border_width = fill ? 0 : 2;
    d.border_color = icol;
    d.border_opa = LV_OPA_COVER;
    lv_draw_rect(ilayer, &d, &a);
}

/* @t centred in the box at x, w wide, its top at y */
static void text(int x, int y, int w, const lv_font_t *font, const char *t)
{
    lv_draw_label_dsc_t d;
    lv_area_t a = { ix + x, iy + y, ix + x + w - 1, iy + 17 };

    lv_draw_label_dsc_init(&d);
    d.color = icol;
    d.font = font;
    d.text = t;
    d.align = LV_TEXT_ALIGN_CENTER;
    lv_draw_label(ilayer, &d, &a);
}

/* the battery (struct ui_status) */
static void battery(const struct ui_status *s)
{
    char t[8];
    int p = s->batt_pct;

    icol = ui_c(s->batt_none || p < 0 ? UI_DIM : s->batt_dim ? UI_FAINT
                : p <= 5 ? UI_RED : p <= 15 ? UI_AMBER : UI_FG);
    frame(0, 0, 36, 18, 3, 0);          /* the body, as tall as TX's frame; its terminal */
    dot(36, 6, 3, 6);
    if (s->batt_none) {
        icol = ui_c(UI_RED);
        ln(13, 5, 23, 13, 2, 1);
        ln(23, 5, 13, 13, 2, 1);
        return;
    }
    if (p < 0) {
        text(1, -1, 36, &ui_font_semi_14, "--");
        return;
    }
    if (s->batt_bars) {                 /* four, a quarter each */
        int n = p < 5 ? 0 : (p + 12) / 25 > 4 ? 4 : (p + 12) / 25;

        for (int i = 0; i < n; i++)
            dot(4 + i * 7, 4, 5, 10);
    } else {
        lv_snprintf(t, sizeof t, "%d", p);
        text(1, -1, 36, &ui_font_semi_14, t);   /* in the middle [measured on the screen] */
    }
    if (s->batt_charging) {             /* a bolt, white, after the terminal */
        int bx = 42;

        icol = ui_c(UI_FG);
        triangle(bx + 8, 1, bx, 10, bx + 5, 10);
        triangle(bx + 3, 8, bx + 8, 8, bx + 1, 17);
    }
}

static void draw(enum icon which, const struct ui_status *s)
{
    switch (which) {
    case I_GPS:                         /* stock's satellite: two panels, the body, the dish */
        if (gps_c[s->gps] == C_OFF)
            break;
        icol = ui_c(gps_c[s->gps]);
        ln(2, 3, 5, 6, 4, 0);
        ln(7, 11, 10, 8, 4, 0);
        ln(12, 13, 15, 16, 4, 0);
        triangle(1, 13, 5, 17, 6, 11);
        break;
    case I_WIFI: {                      /* a dot and three arcs; the missing bars faint */
        int lit = s->wifi == UI_WIFI_CONNECTED ? s->wifi_bars : 3;

        if (wifi_c[s->wifi] == C_OFF)
            break;
        /* connected on one bar: amber, a weak signal */
        icol = ui_c(s->wifi == UI_WIFI_CONNECTED && lit <= 1 ? UI_AMBER : wifi_c[s->wifi]);
        dot(8, 13, 3, 3);
        for (int i = 0; i < 3; i++) {
            if (i == lit)
                icol = ui_c(UI_FAINT);
            arc(9, 15, 4 + 4 * i, 225, 315);
        }
        break;
    }
    case I_BT:                          /* the Bluetooth rune */
        if (bt_c[s->bt] == C_OFF)
            break;
        icol = ui_c(bt_c[s->bt]);
        ln(2, 6, 8, 12, 2, 1);
        ln(8, 12, 5, 15, 2, 1);
        ln(5, 15, 5, 3, 2, 1);
        ln(5, 3, 8, 6, 2, 1);
        ln(8, 6, 2, 12, 2, 1);
        break;
    case I_USB:                         /* the USB trident */
        if (usb_c[s->usb] == C_OFF)
            break;
        icol = ui_c(usb_c[s->usb]);
        ln(6, 2, 6, 16, 2, 1);
        ln(6, 2, 3, 5, 2, 1);
        ln(6, 2, 9, 5, 2, 1);
        ln(6, 13, 2, 10, 2, 1);
        ln(2, 10, 2, 8, 2, 1);
        ln(6, 11, 10, 8, 2, 1);
        dot(9, 6, 3, 3);
        break;
    case I_BATT:
        battery(s);
        break;
    case I_POWER:                       /* "DC", "USB" in a frame; nothing on the battery */
        if (s->power == UI_PWR_BATTERY)
            break;
        icol = ui_c(UI_FG);
        frame(0, 0, 30, 18, 3, 0);
        text(0, 1, 30, &ui_font_semi_12, s->power == UI_PWR_DC ? "DC" : "USB");
        break;
    case I_SD:                          /* a card with a clipped corner and contacts */
        if (sd_c[s->sd] == C_OFF)
            break;
        icol = ui_c(sd_c[s->sd]);
        ln(1, 16, 11, 16, 2, 1);
        ln(11, 16, 11, 2, 2, 1);
        ln(11, 2, 5, 2, 2, 1);
        ln(5, 2, 1, 6, 2, 1);
        ln(1, 6, 1, 16, 2, 1);
        ln(5, 6, 5, 8, 2, 1);
        ln(8, 6, 8, 8, 2, 1);
        break;
    case I_PHONES:                      /* headphones: the band, two ear cups */
        if (!s->phones)
            break;
        icol = ui_c(UI_FG);
        arc(9, 10, 8, 180, 360);
        frame(0, 9, 5, 9, 2, 1);
        frame(14, 9, 5, 9, 2, 1);
        break;
    case I_STEREO:                      /* two rings, overlapping */
        if (!s->stereo)
            break;
        icol = ui_c(UI_FG);
        ring(6, 9, 6);
        ring(13, 9, 6);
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
    b->tx = ui_box(o, 4, 2, 30, 18);    /* "TX" in a frame (ui_status_bar_set) */
    lv_obj_set_style_radius(b->tx, 3, 0);
    lv_obj_set_style_border_width(b->tx, 2, 0);
    lv_obj_set_style_bg_color(b->tx, ui_c(UI_RED), 0);
    lv_obj_set_style_bg_opa(b->tx, LV_OPA_TRANSP, 0);
    b->tx_text = ui_text(b->tx, &ui_font_bold_16, UI_RED, "TX");
    lv_obj_center(b->tx_text);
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

    if (b->first || s->tx != was->tx || s->tx_ok != was->tx_ok) {
        uint32_t c = s->tx || s->tx_ok ? UI_RED : UI_FAINT;

        lv_obj_set_style_bg_opa(b->tx, s->tx ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(b->tx, ui_c(c), 0);
        lv_obj_set_style_text_color(b->tx_text, ui_c(s->tx ? UI_FG : c), 0);
    }
    if (b->first || s->batt_pct != was->batt_pct || s->batt_none != was->batt_none ||
        s->batt_charging != was->batt_charging || s->batt_bars != was->batt_bars || s->batt_dim != was->batt_dim)
        lv_obj_invalidate(b->icon[I_BATT]);
    if (b->first || s->power != was->power)
        lv_obj_invalidate(b->icon[I_POWER]);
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
    if (b->first || s->phones != was->phones)
        lv_obj_invalidate(b->icon[I_PHONES]);
    if (b->first || s->stereo != was->stereo)
        lv_obj_invalidate(b->icon[I_STEREO]);
    *was = *s;
    b->first = false;
}
