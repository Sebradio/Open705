/* The GPS page: see gps_ui.h. Drawn after OpenDMR's GPS screen
 * (src/app/gps_screen.c there): three elevation rings and a cross, small
 * dots for the satellites with their names beside them, level bars with
 * a track for their SNR, labels dim and values bright. The colours say how
 * well a satellite is heard (snr_colour()); the letter before its number
 * says which system it is (G GPS, R GLONASS, E Galileo, C BeiDou, J QZSS):
 * this receiver hears GPS, QZSS and GLONASS only.
 *
 * It only reads struct gps (drivers/gps.c); the sky and the bars are drawn
 * in their objects' draw events and redrawn when the receiver publishes a
 * new second (gps.cycle). */
#include "FreeRTOS.h"
#include "task.h"
#include "gps.h"
#include "gps_ui.h"
#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "settings.h"
#include "theme.h"

#define SKY_W   232                     /* the left half */
#define KEY_H   38
#define COL_X   244                     /* the right half's two columns */
#define COL2_X  364
#define VAL_DX  40                      /* a value after its label: left column */
#define VAL_DX2 44                      /* right column ("HDOP", "Local") */
#define BAR_W   17                      /* an SNR bar's slot */
#define BARS    13
#define SNR_TOP 50                      /* a full bar, dB-Hz */

static struct {
    lv_obj_t *root, *sky, *bars, *chip, *chip_text;
    lv_obj_t *grid, *sats, *pos, *alt, *hdop, *utc, *local;
    lv_obj_t *k_on, *track, *knob, *k_log;
    void (*exit)(void);
    unsigned cycle;                     /* gps.cycle shown */
    /* the satellites drawn: a copy taken at the update, as LVGL draws an
     * object in strips and the GPS task may publish between them */
    struct gps_sat sat[GPS_SATS];
    int n_sat;
    int on, raw;                        /* the keys' looks shown */
} g;

/* how well it is heard: red under 20 dB-Hz, amber to 30, green to 40,
 * cyan above; faint when not heard */
static uint32_t snr_colour(int snr)
{
    return snr < 0 ? UI_FAINT : snr < 20 ? UI_RED : snr < 30 ? UI_AMBER : snr < 40 ? UI_GREEN : UI_CYAN;
}

/* "G12", "R05", "J193" */
static void sat_name(char *t, int size, const struct gps_sat *s)
{
    static const char letter[GPS_SYS_N] = { 'G', 'R', 'E', 'C', 'J' };

    lv_snprintf(t, size, "%c%02d", s->sys < GPS_SYS_N ? letter[s->sys] : '?', s->prn);
}

/* ------------------------------------------------------------ drawing helpers */

static lv_layer_t *layer;

static void line(int x1, int y1, int x2, int y2, uint32_t colour)
{
    lv_draw_line_dsc_t d;

    lv_draw_line_dsc_init(&d);
    d.color = ui_c(colour);
    d.width = 1;
    d.p1.x = x1, d.p1.y = y1, d.p2.x = x2, d.p2.y = y2;
    lv_draw_line(layer, &d);
}

#define NO_FILL 0xFF000000u             /* circle(): only the edge */

/* a circle of radius @r: filled with @fill (or NO_FILL), an @edge_w px @edge */
static void circle(int cx, int cy, int r, uint32_t fill, uint32_t edge, int edge_w)
{
    lv_draw_rect_dsc_t d;
    lv_area_t a = { cx - r, cy - r, cx + r, cy + r };

    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_opa = fill == NO_FILL ? LV_OPA_TRANSP : LV_OPA_COVER;
    d.bg_color = ui_c(fill == NO_FILL ? 0 : fill);
    d.border_width = edge_w;
    d.border_color = ui_c(edge);
    lv_draw_rect(layer, &d, &a);
}

/* a bar with round ends */
static void pill(int x, int y, int w, int h, uint32_t colour)
{
    lv_draw_rect_dsc_t d;
    lv_area_t a = { x, y, x + w - 1, y + h - 1 };

    lv_draw_rect_dsc_init(&d);
    d.radius = w / 2;
    d.bg_color = ui_c(colour);
    lv_draw_rect(layer, &d, &a);
}

/* @t at (@x, @y): its left edge there, or (@centre) its middle */
static void text_at(int x, int y, const char *t, uint32_t colour, int centre)
{
    lv_draw_label_dsc_t d;
    lv_area_t a = { centre ? x - 24 : x, y, centre ? x + 24 : x + 48, y + 15 };

    lv_draw_label_dsc_init(&d);
    d.color = ui_c(colour);
    d.font = &ui_font_semi_12;
    d.text = t;
    d.align = centre ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT;
    lv_draw_label(layer, &d, &a);
}

/* ------------------------------------------------------------ the sky */

static void on_sky_draw(lv_event_t *e)
{
    lv_area_t a;
    int cx, cy, r;

    lv_obj_get_coords(lv_event_get_target(e), &a);
    layer = lv_event_get_layer(e);
    cx = (a.x1 + a.x2) / 2;
    cy = (a.y1 + a.y2) / 2;
    r = lv_area_get_height(&a) / 2 - 8;
    for (int i = 1; i <= 3; i++)                /* 60, 30 and 0 degrees up */
        circle(cx, cy, r * i / 3, NO_FILL, i == 3 ? 0x3A5A78 : UI_EDGE, 1);
    line(cx - r, cy, cx + r, cy, UI_EDGE);
    line(cx, cy - r, cx, cy + r, UI_EDGE);
    text_at(cx, cy - r + 3, "N", UI_CYAN, 1);
    text_at(cx, cy + r - 17, "S", UI_DIM, 1);
    text_at(cx + r - 9, cy - 16, "E", UI_DIM, 1);
    text_at(cx - r + 9, cy - 16, "W", UI_DIM, 1);
    /* the ones not heard first, so the heard ones are on top */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < g.n_sat; i++) {
            const struct gps_sat *s = &g.sat[i];
            int heard = s->snr >= 0, d = r * (90 - (s->el > 90 ? 90 : s->el)) / 90;
            int x = cx + d * lv_trigo_sin((int16_t)s->az) / LV_TRIGO_SIN_MAX;
            int y = cy - d * lv_trigo_cos((int16_t)s->az) / LV_TRIGO_SIN_MAX;
            uint32_t col = snr_colour(s->snr);
            char t[6];

            if (heard != pass)
                continue;
            if (s->used)                        /* in the position: a white ring round it */
                circle(x, y, 7, NO_FILL, UI_FG, 1);
            if (heard)
                circle(x, y, 4, col, col, 0);
            else
                circle(x, y, 3, NO_FILL, col, 1);
            sat_name(t, sizeof t, s);
            text_at(x + 8, y - 14, t, heard ? UI_FG : UI_FAINT, 0);
        }
}

/* ------------------------------------------------------------ the SNR bars */

static void on_bars_draw(lv_event_t *e)
{
    lv_area_t a;
    int order[GPS_SATS], n = 0, h, w = BAR_W - 6;

    lv_obj_get_coords(lv_event_get_target(e), &a);
    layer = lv_event_get_layer(e);
    h = lv_area_get_height(&a) - 16;            /* the numbers under */
    /* strongest first; the ones not heard last */
    for (int i = 0; i < g.n_sat; i++)
        order[n++] = i;
    for (int i = 1; i < n; i++)
        for (int k = i; k > 0 && g.sat[order[k]].snr > g.sat[order[k - 1]].snr; k--) {
            int t = order[k];

            order[k] = order[k - 1], order[k - 1] = t;
        }
    for (int i = 0; i < BARS; i++) {
        int x = a.x1 + i * BAR_W + 3;

        pill(x, a.y1, w, h, UI_EDGE_DIM);       /* the track */
        if (i < n) {
            const struct gps_sat *s = &g.sat[order[i]];
            int bh = s->snr > 0 ? h * (s->snr > SNR_TOP ? SNR_TOP : s->snr) / SNR_TOP : 0;
            char t[6];

            if (bh) {
                if (bh < w)                     /* at least as high as wide (its round ends) */
                    bh = w;
                pill(x, a.y1 + h - bh, w, bh, snr_colour(s->snr));
            }
            lv_snprintf(t, sizeof t, "%d", s->prn % 100);
            text_at(x + w / 2, a.y1 + h + 2, t, s->used ? UI_FG : UI_DIM, 1);
        }
    }
}

/* ------------------------------------------------------------ the keys */

static void save_on(int on)
{
    struct settings s;

    settings_get(&s);
    s.gps_off = !on;
    settings_set(&s);
}

static void on_key(lv_event_t *e)
{
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0:                                     /* GPS ON / OFF */
        gps_set_on(!gps_wanted());
        save_on(gps_wanted());
        break;
    case 1:
        menu_ui_note(gps_request("GSP") < 0 ? "GPS is off" : "Hot start");
        break;
    case 2:
        menu_ui_note(gps_request("GCD") < 0 ? "GPS is off" : "Cold start");
        break;
    case 3:
        gps.raw = !gps.raw;
        break;
    default:
        if (g.exit)
            g.exit();
        break;
    }
}

static lv_obj_t *key(int i, int y, const char *name, lv_obj_t **text)
{
    lv_obj_t *k = ui_box(g.root, 6 + i * 94, y, 88, KEY_H), *l;

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_set_style_bg_color(k, ui_c(0x34445C), LV_STATE_PRESSED);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    l = ui_text(k, &ui_font_bold_16, UI_FG, name);
    lv_obj_center(l);
    if (text)
        *text = l;
    return k;
}

/* ------------------------------------------------------------ the page */

/* a dim label at (@x, @y) and the label for its value after it */
static lv_obj_t *field(int x, int y, const char *name, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = ui_text(g.root, &ui_font_semi_12, UI_DIM, name);

    lv_obj_set_pos(l, x, y + 3);
    l = ui_text(g.root, font, colour, "");
    lv_obj_set_pos(l, x + (x == COL2_X ? VAL_DX2 : VAL_DX), y);
    return l;
}

void gps_ui_build(lv_obj_t *root, int top, void (*exit)(void))
{
    int h, ky;

    lv_obj_update_layout(root);                 /* its size is known only after this */
    h = lv_obj_get_height(root);
    ky = h - KEY_H - 4;
    g.root = root;
    g.exit = exit;

    /* the sky, on a panel of its own */
    g.sky = ui_box(root, 6, top + 4, SKY_W - 6, ky - top - 8);
    ui_panel_style(g.sky, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    lv_obj_add_event_cb(g.sky, on_sky_draw, LV_EVENT_DRAW_MAIN_END, 0);

    /* the fix: a chip in the title bar's right end */
    g.chip = ui_box(root, LV_HOR_RES - 86, 3, 78, top - 6);
    lv_obj_set_style_radius(g.chip, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g.chip, LV_OPA_COVER, 0);
    g.chip_text = ui_text(g.chip, &ui_font_semi_12, UI_BG0, "");
    lv_obj_center(g.chip_text);

    /* the figures */
    g.grid = field(COL_X, top + 6, "Grid", &ui_font_bold_18, UI_CYAN);
    g.sats = field(COL2_X, top + 6, "Sats", &ui_font_bold_16, UI_FG);
    g.pos = field(COL_X, top + 30, "Pos", &ui_font_semi_14, UI_FG);
    g.alt = field(COL_X, top + 49, "Alt", &ui_font_semi_14, UI_FG);
    g.hdop = field(COL2_X, top + 49, "HDOP", &ui_font_semi_14, UI_FG);
    g.utc = field(COL_X, top + 68, "UTC", &ui_font_semi_14, UI_FG);
    g.local = field(COL2_X, top + 68, "Local", &ui_font_semi_14, UI_AMBER);

    g.bars = ui_box(root, COL_X - 4, top + 92, BARS * BAR_W, ky - top - 96);
    lv_obj_add_event_cb(g.bars, on_bars_draw, LV_EVENT_DRAW_MAIN_END, 0);

    /* GPS on / off: a switch on its own (no key round it), green with its
     * knob right when on; a touch anywhere in the first key's place */
    g.k_on = ui_box(root, 6, ky, 88, KEY_H);
    lv_obj_add_flag(g.k_on, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g.k_on, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    g.track = ui_box(g.k_on, 0, 0, 48, 24);
    lv_obj_set_style_radius(g.track, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g.track, LV_OPA_COVER, 0);
    lv_obj_center(g.track);
    g.knob = ui_box(g.track, 0, 0, 20, 20);
    lv_obj_set_style_radius(g.knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g.knob, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(g.knob, ui_c(UI_FG), 0);
    key(1, ky, "HOT", 0);                       /* a hot start (@GSP) */
    key(2, ky, "COLD", 0);                      /* a cold start (@GCD) */
    g.k_log = key(3, ky, "NMEA", 0);            /* the sentences to the log */
    ui_return_icon(key(4, ky, "", 0));          /* back, as on the other pages */
    g.cycle = gps.cycle - 1;                    /* everything at the first update */
    g.on = g.raw = -1;
    gps_ui_update();
}

void gps_ui_closed(void)
{
    g.root = 0;
}

static void chip(const char *t, uint32_t colour)
{
    lv_label_set_text(g.chip_text, t);
    lv_obj_set_style_bg_color(g.chip, ui_c(colour), 0);
}

/* degrees x 10^6 as "43.82944°N" */
static void degrees(char *t, int size, int32_t v, char plus, char minus)
{
    uint32_t m = (uint32_t)(v < 0 ? -v : v) + 5;   /* rounded to 5 decimals */

    lv_snprintf(t, size, "%lu.%05lu\xC2\xB0%c", (unsigned long)(m / 1000000),
                (unsigned long)(m % 1000000 / 10), v < 0 ? minus : plus);
}

void gps_ui_update(void)
{
    char t[16], u[16];
    int used = 0, on = gps_wanted();

    if (!g.root)
        return;
    if (on != g.on) {
        g.on = on;
        lv_obj_set_style_bg_color(g.track, ui_c(on ? UI_GREEN : UI_FAINT), 0);
        lv_obj_align(g.knob, on ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, on ? -2 : 2, 0);
        lv_obj_set_style_bg_color(g.knob, ui_c(on ? UI_FG : UI_DIM), 0);
    }
    if (gps.raw != g.raw) {
        g.raw = gps.raw;
        ui_tile_style(g.k_log, g.raw ? UI_TILE_CYAN : UI_TILE_NORMAL);
    }
    if (gps.cycle == g.cycle)
        return;
    taskENTER_CRITICAL();
    g.cycle = gps.cycle;
    memcpy(g.sat, gps.sat, sizeof g.sat);
    g.n_sat = gps.n_sat;
    taskEXIT_CRITICAL();

    if (!gps.on)
        chip(on ? "STARTING" : "GPS OFF", UI_FAINT);
    else if (!gps.fix)
        chip("NO FIX", UI_AMBER);
    else
        chip(gps.fix_type == 2 ? "2D FIX" : "3D FIX", UI_GREEN);

    for (int i = 0; i < g.n_sat; i++)
        used += g.sat[i].used;
    gps_grid(t);
    lv_label_set_text(g.grid, t[0] ? t : "--");
    if (gps.on)
        lv_label_set_text_fmt(g.sats, "%d / %d", used, g.n_sat);
    else
        lv_label_set_text(g.sats, "--");
    if (gps.fix) {
        degrees(t, sizeof t, gps.lat_e6, 'N', 'S');
        degrees(u, sizeof u, gps.lon_e6, 'E', 'W');
        lv_label_set_text_fmt(g.pos, "%s   %s", t, u);
        lv_label_set_text_fmt(g.alt, "%ld m", (long)gps.alt_dm / 10);
        if (gps.hdop_x10 >= 0)
            lv_label_set_text_fmt(g.hdop, "%d.%d", gps.hdop_x10 / 10, gps.hdop_x10 % 10);
    } else {
        lv_label_set_text(g.pos, "--");
        lv_label_set_text(g.alt, "--");
        lv_label_set_text(g.hdop, "--");
    }
    if (gps.on && gps.time_ok) {
        struct settings s;
        int m;

        settings_get(&s);
        m = ((gps.hh * 60 + gps.mm + s.utc_offset_q * 15) % 1440 + 1440) % 1440;
        lv_label_set_text_fmt(g.utc, "%02d:%02d:%02d", gps.hh, gps.mm, gps.ss);
        lv_label_set_text_fmt(g.local, "%02d:%02d:%02d", m / 60, m % 60, gps.ss);
    } else {
        lv_label_set_text(g.utc, "--");
        lv_label_set_text(g.local, "--");
    }
    lv_obj_invalidate(g.sky);
    lv_obj_invalidate(g.bars);
}
