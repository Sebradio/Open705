/* Vintage Kenwood TS-990S analog galvanometer S-meter (ts990_meter.h). */
#include <stdint.h>
#include "ts990_meter.h"
#include "theme.h"

/* Two static RGB565 backing buffers for the pre-baked dial faceplates
 * (~36 KB compact + ~124 KB large = 160 KB BSS; baked once per theme change) */
static uint16_t fb_compact[UI_TS990_COMPACT_W * UI_TS990_COMPACT_H] __attribute__((aligned(4)));
static uint16_t fb_large[UI_TS990_LARGE_W * UI_TS990_LARGE_H] __attribute__((aligned(4)));
static int baked_compact_theme = -1;
static int baked_large_theme = -1;

struct ts990_state {
    int large;
    int theme;
    int needle;
    int tx;
    int target;                         /* 0..1000 */
    int pos;                            /* smoothed 0..1000 */
    int vel;                            /* fixed-point velocity */
    lv_image_dsc_t img;
};

static inline uint16_t rgb565(int r, int g, int b)
{
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void lerp_rgb(int t, int max_t, int r0, int g0, int b0, int r1, int g1, int b1,
                     int *r, int *g, int *b)
{
    *r = r0 + (r1 - r0) * t / max_t;
    *g = g0 + (g1 - g0) * t / max_t;
    *b = b0 + (b1 - b0) * t / max_t;
}

/* Pre-bake the recessed gunmetal bezel, warm ivory/amber/night gradient,
 * twin top incandescent lamp hotspots, inner bezel shadows, and glass sheen */
static void bake_face(uint16_t *fb, int w, int h, int theme)
{
    int pad = h > 95 ? 5 : 4;
    int ix = pad, iy = pad, iw = w - pad * 2, ih = h - pad * 2;
    int lamp1_x = ix + iw * 27 / 100;
    int lamp2_x = ix + iw * 73 / 100;
    int lamp_y = iy - 2;
    int lamp_r = iw * 42 / 100;
    int lamp_r2 = lamp_r * lamp_r;
    int top_sh = h > 95 ? 16 : 10;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int r, g, b;

            /* 1. Outer recessed metallic bezel */
            if (x < ix - 1 || x >= ix + iw + 1 || y < iy - 1 || y >= iy + ih + 1) {
                /* Rounded corners mask (subtle dark outer corner) */
                int dx = x < 4 ? 4 - x : x >= w - 4 ? x - (w - 5) : 0;
                int dy = y < 4 ? 4 - y : y >= h - 4 ? y - (h - 5) : 0;
                if (dx * dx + dy * dy > 20) {
                    fb[y * w + x] = rgb565(12, 17, 25);
                    continue;
                }
                if (y < h / 5)
                    lerp_rgb(y, h / 5, 76, 85, 98, 31, 36, 43, &r, &g, &b);
                else if (y < h * 85 / 100)
                    lerp_rgb(y - h / 5, h * 65 / 100, 31, 36, 43, 17, 21, 26, &r, &g, &b);
                else
                    lerp_rgb(y - h * 85 / 100, h - h * 85 / 100, 17, 21, 26, 54, 62, 72, &r, &g, &b);
                fb[y * w + x] = rgb565(r, g, b);
                continue;
            }
            /* 2. 1px matte black inner frame */
            if (x == ix - 1 || x == ix + iw || y == iy - 1 || y == iy + ih) {
                fb[y * w + x] = rgb565(8, 10, 13);
                continue;
            }

            /* 3. Backlit vintage dial faceplate vertical gradient */
            int ly = y - iy, lx = x - ix;
            if (theme == TS990_THEME_NIGHT) {
                if (ly < ih * 60 / 100)
                    lerp_rgb(ly, ih * 60 / 100, 29, 38, 51, 16, 22, 32, &r, &g, &b);
                else
                    lerp_rgb(ly - ih * 60 / 100, ih - ih * 60 / 100, 16, 22, 32, 8, 12, 18, &r, &g, &b);
            } else if (theme == TS990_THEME_AMBER) {
                if (ly < ih * 48 / 100)
                    lerp_rgb(ly, ih * 48 / 100, 255, 217, 140, 240, 180, 76, &r, &g, &b);
                else if (ly < ih * 85 / 100)
                    lerp_rgb(ly - ih * 48 / 100, ih * 37 / 100, 240, 180, 76, 201, 133, 36, &r, &g, &b);
                else
                    lerp_rgb(ly - ih * 85 / 100, ih - ih * 85 / 100, 201, 133, 36, 143, 89, 18, &r, &g, &b);
            } else {
                /* TS-990S warm cream-ivory */
                if (ly < ih * 55 / 100)
                    lerp_rgb(ly, ih * 55 / 100, 251, 245, 228, 239, 226, 196, &r, &g, &b);
                else if (ly < ih * 88 / 100)
                    lerp_rgb(ly - ih * 55 / 100, ih * 33 / 100, 239, 226, 196, 215, 195, 154, &r, &g, &b);
                else
                    lerp_rgb(ly - ih * 88 / 100, ih - ih * 88 / 100, 215, 195, 154, 180, 156, 112, &r, &g, &b);
            }

            /* 4. Twin incandescent lamp glow at top-left and top-right */
            int d1 = (x - lamp1_x) * (x - lamp1_x) + (y - lamp_y) * (y - lamp_y);
            int d2 = (x - lamp2_x) * (x - lamp2_x) + (y - lamp_y) * (y - lamp_y);
            int dmin = d1 < d2 ? d1 : d2;
            if (dmin < lamp_r2) {
                int k = (lamp_r2 - dmin) * 100 / lamp_r2;
                k = k * k / 100;        /* smooth falloff */
                if (theme == TS990_THEME_NIGHT) {
                    r += k * 24 / 100;
                    g += k * 20 / 100;
                    b += k * 12 / 100;
                } else if (theme == TS990_THEME_AMBER) {
                    r += k * 42 / 100;
                    g += k * 38 / 100;
                    b += k * 26 / 100;
                } else {
                    r += k * 28 / 100;
                    g += k * 22 / 100;
                    b += k * 10 / 100;
                }
            }

            /* 5. Recessed inner bezel shadows (top + left + right) */
            if (ly < top_sh) {
                int sh = (top_sh - ly) * 42 / top_sh;
                r = r * (100 - sh) / 100;
                g = g * (100 - sh) / 100;
                b = b * (100 - sh) / 100;
            }
            if (lx < 9) {
                int sh = (9 - lx) * 26 / 9;
                r = r * (100 - sh) / 100;
                g = g * (100 - sh) / 100;
                b = b * (100 - sh) / 100;
            } else if (lx >= iw - 9) {
                int sh = (lx - (iw - 10)) * 26 / 9;
                r = r * (100 - sh) / 100;
                g = g * (100 - sh) / 100;
                b = b * (100 - sh) / 100;
            }

            /* 6. Diagonal vintage glass cover sheen */
            if (lx * 100 / iw + ly * 130 / ih < 58) {
                int gl = (58 - (lx * 100 / iw + ly * 130 / ih)) * 18 / 58;
                r += gl;
                g += gl;
                b += gl;
            }

            fb[y * w + x] = rgb565(r, g, b);
        }
    }
}

static void ensure_baked(struct ts990_state *st)
{
    int w = st->large ? UI_TS990_LARGE_W : UI_TS990_COMPACT_W;
    int h = st->large ? UI_TS990_LARGE_H : UI_TS990_COMPACT_H;
    uint16_t *fb = st->large ? fb_large : fb_compact;
    int *cached = st->large ? &baked_large_theme : &baked_compact_theme;

    if (*cached != st->theme) {
        bake_face(fb, w, h, st->theme);
        *cached = st->theme;
    }
    st->img.header.magic = LV_IMAGE_HEADER_MAGIC;
    st->img.header.cf = LV_COLOR_FORMAT_RGB565;
    st->img.header.w = (uint32_t)w;
    st->img.header.h = (uint32_t)h;
    st->img.header.stride = (uint32_t)(w * 2);
    st->img.data_size = (uint32_t)(w * h * 2);
    st->img.data = (const uint8_t *)fb;
}

/* Sub-degree trig (angle in tenths of a degree, 0 = right, 2700 = up, clockwise) */
static void polar_pt(int cx, int cy, int r, int ang10, int *ox, int *oy)
{
    int deg = ang10 / 10;
    int frac = ang10 - deg * 10;
    int c0 = lv_trigo_cos((int16_t)deg), c1 = lv_trigo_cos((int16_t)(deg + 1));
    int s0 = lv_trigo_sin((int16_t)deg), s1 = lv_trigo_sin((int16_t)(deg + 1));
    int c = c0 + (c1 - c0) * frac / 10;
    int s = s0 + (s1 - s0) * frac / 10;

    *ox = cx + r * c / LV_TRIGO_SIN_MAX;
    *oy = cy + r * s / LV_TRIGO_SIN_MAX;
}

static int meter_target_pos(const struct ui_meter *m)
{
    if (m->tx) {
        if (m->po_mw <= 0)
            return 0;
        int p = m->po_mw * 1000 / 10000;
        return p > 1000 ? 1000 : p;
    }
    int db = m->s_db;
    if (db == UI_METER_S_NONE || db <= -54)
        return 0;
    if (db <= 0)
        return (db + 54) * 560 / 54;
    if (db >= 60)
        return 1000;
    return 560 + db * 440 / 60;
}

static void draw_needle(lv_layer_t *layer, int cx, int cy, int r, int y_floor, int ang10, int large,
                        int ox, int oy, lv_color_t col_main, lv_color_t col_tip, int has_tip,
                        lv_opa_t opa, int extra_w)
{
    int r0 = r - (large ? 84 : 48);
    int r1 = r - (large ? 46 : 26);
    int r2 = r - (large ? 18 : 10);
    int r3 = r + (large ? 8 : 5);
    int x0, y0, x1, y1, x2, y2, x3, y3;
    lv_draw_line_dsc_t ln;

    polar_pt(cx, cy, r0, ang10, &x0, &y0);
    polar_pt(cx, cy, r1, ang10, &x1, &y1);
    polar_pt(cx, cy, r2, ang10, &x2, &y2);
    polar_pt(cx, cy, r3, ang10, &x3, &y3);

    /* Keep needle base strictly inside the glass window above the bottom bezel */
    if (y0 + oy > y_floor && y0 != y3) {
        int dy = y3 - y0;
        int want_y = y_floor - oy;
        x0 = x3 + (x0 - x3) * (want_y - y3) / (-dy);
        y0 = want_y;
    }
    if (y1 + oy > y_floor) {
        x1 = x0;
        y1 = y0;
    }

    lv_draw_line_dsc_init(&ln);
    ln.round_start = 1;
    ln.round_end = 1;
    ln.opa = opa;

    /* Base section (widest) */
    ln.color = col_main;
    ln.width = (large ? 4 : 3) + extra_w;
    ln.p1.x = x0 + ox; ln.p1.y = y0 + oy;
    ln.p2.x = x1 + ox; ln.p2.y = y1 + oy;
    lv_draw_line(layer, &ln);

    /* Mid section (tapered) */
    ln.width = (large ? 3 : 2) + extra_w;
    ln.p1.x = x1 + ox; ln.p1.y = y1 + oy;
    ln.p2.x = x2 + ox; ln.p2.y = y2 + oy;
    lv_draw_line(layer, &ln);

    /* Fine tip section */
    ln.color = has_tip ? col_tip : col_main;
    ln.width = (large ? 2 : 1) + extra_w;
    ln.p1.x = x2 + ox; ln.p1.y = y2 + oy;
    ln.p2.x = x3 + ox; ln.p2.y = y3 + oy;
    lv_draw_line(layer, &ln);
}

static void on_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    struct ts990_state *st = lv_obj_get_user_data(o);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    int w, h, pad, ix, iy, iw, ih, large, is_dark;
    int cx, cy, r, a0, a1, a_s9;

    if (!st)
        return;
    ensure_baked(st);
    lv_obj_get_coords(o, &a);
    w = lv_area_get_width(&a);
    h = lv_area_get_height(&a);
    large = st->large;
    is_dark = st->theme == TS990_THEME_NIGHT;
    pad = large ? 5 : 4;
    ix = a.x1 + pad;
    iy = a.y1 + pad;
    iw = w - pad * 2;
    ih = h - pad * 2;

    /* 1. Blit pre-baked vintage dial faceplate */
    {
        lv_draw_image_dsc_t idsc;

        lv_draw_image_dsc_init(&idsc);
        idsc.src = &st->img;
        lv_draw_image(layer, &idsc, &a);
    }

    /* 2. Arc geometry matching our vintage TS-990S mockup */
    cx = ix + iw / 2;
    r = large ? iw * 70 / 100 : iw * 72 / 100;
    cy = iy + ih + r - (large ? ih * 68 / 100 : ih * 62 / 100);
    int span = large ? 62 : 60;
    a0 = 270 - span / 2;                /* LVGL: 270 deg = straight up */
    a1 = 270 + span / 2;
    a_s9 = a0 + span * 56 / 100;

    lv_color_t col_main = ui_c(is_dark ? 0xE6EDF5 : 0x1A1714);
    lv_color_t col_sub  = ui_c(is_dark ? 0x8FA2B8 : 0x3A3228);
    lv_color_t col_red  = ui_c(is_dark ? 0xF24C44 : 0xC61F1A);
    lv_color_t col_grn  = ui_c(is_dark ? 0x4ADE80 : 0x167A3E);

    /* 3. Printed arcs: S1..S9 charcoal, S9..+60 bold crimson, lower PO/ALC/SWR */
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center.x = cx;
    arc.center.y = cy;

    arc.radius = r;
    arc.width = large ? 2 : 2;
    arc.color = col_main;
    arc.start_angle = a0;
    arc.end_angle = a_s9;
    lv_draw_arc(layer, &arc);

    arc.radius = r + (large ? 2 : 1);
    arc.width = large ? 5 : 3;
    arc.color = col_red;
    arc.start_angle = a_s9;
    arc.end_angle = a1;
    lv_draw_arc(layer, &arc);

    arc.radius = r - (large ? 6 : 4);
    arc.width = 1;
    arc.color = col_sub;
    arc.start_angle = a0;
    arc.end_angle = a1;
    lv_draw_arc(layer, &arc);

    int r_sub = r - (large ? 18 : 11);
    arc.radius = r_sub;
    arc.width = 1;
    arc.color = col_sub;
    arc.start_angle = a0;
    arc.end_angle = a1;
    lv_draw_arc(layer, &arc);

    /* Green ALC zone bar */
    arc.radius = r_sub - (large ? 3 : 2);
    arc.width = large ? 3 : 2;
    arc.color = col_grn;
    arc.start_angle = a0 + span * 18 / 100;
    arc.end_angle = a0 + span * 58 / 100;
    lv_draw_arc(layer, &arc);

    /* 4. Minor & major ticks + printed numbers */
    static const int minor_p[] = {
        0, 60, 122, 185, 247, 310, 372, 435, 497, 560, 632, 705, 777, 850, 920, 990
    };
    lv_draw_line_dsc_t ln;
    lv_draw_line_dsc_init(&ln);
    ln.width = 1;
    for (unsigned i = 0; i < sizeof minor_p / sizeof minor_p[0]; i++) {
        int p = minor_p[i];
        int ang10 = a0 * 10 + span * p / 100;
        int x1, y1, x2, y2;

        polar_pt(cx, cy, r - (large ? 6 : 4), ang10, &x1, &y1);
        polar_pt(cx, cy, r + (large ? 2 : 1), ang10, &x2, &y2);
        ln.color = p > 565 ? col_red : col_main;
        ln.p1.x = x1; ln.p1.y = y1;
        ln.p2.x = x2; ln.p2.y = y2;
        lv_draw_line(layer, &ln);
    }

    static const struct { const char *t; int p; int red; } marks[] = {
        { "1", 60, 0 }, { "3", 185, 0 }, { "5", 310, 0 }, { "7", 435, 0 },
        { "9", 560, 0 }, { "+20", 705, 1 }, { "+40", 850, 1 }, { "+60", 990, 1 },
    };
    lv_draw_label_dsc_t lbl;
    lv_draw_label_dsc_init(&lbl);
    lbl.font = large ? &ui_font_semi_12 : &ui_font_semi_10;
    lbl.align = LV_TEXT_ALIGN_CENTER;
    ln.width = large ? 2 : 1;
    for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; i++) {
        int ang10 = a0 * 10 + span * marks[i].p / 100;
        int x1, y1, x2, y2, tx, ty;

        polar_pt(cx, cy, r - (large ? 9 : 6), ang10, &x1, &y1);
        polar_pt(cx, cy, r + (large ? 5 : 3), ang10, &x2, &y2);
        ln.color = marks[i].red ? col_red : col_main;
        ln.p1.x = x1; ln.p1.y = y1;
        ln.p2.x = x2; ln.p2.y = y2;
        lv_draw_line(layer, &ln);

        /* On compact, skip "+40" label so "+20" and "+60" have breathing room */
        if (!large && marks[i].p == 850)
            continue;
        polar_pt(cx, cy, r + (large ? 15 : 10), ang10, &tx, &ty);
        lv_area_t box = { tx - 16, ty - 7, tx + 16, ty + 7 };
        lbl.text = marks[i].t;
        lbl.color = marks[i].red ? col_red : col_main;
        lv_draw_label(layer, &lbl, &box);
    }

    /* Scale legends */
    lbl.font = large ? &ui_font_semi_12 : &ui_font_semi_10;
    lbl.align = LV_TEXT_ALIGN_LEFT;
    lbl.color = col_main;
    lbl.text = st->tx ? "Po" : "S";
    {
        lv_area_t box = { ix + (large ? 14 : 6), iy + (large ? 30 : 18), ix + 48, iy + 50 };
        lv_draw_label(layer, &lbl, &box);
    }
    lbl.align = LV_TEXT_ALIGN_RIGHT;
    lbl.color = col_red;
    lbl.text = st->tx ? "W" : "dB";
    {
        lv_area_t box = { ix + iw - 42, iy + (large ? 30 : 18), ix + iw - (large ? 12 : 5), iy + 50 };
        lv_draw_label(layer, &lbl, &box);
    }

    lbl.font = &ui_font_semi_10;
    lbl.color = col_sub;
    lbl.align = LV_TEXT_ALIGN_LEFT;
    lbl.text = large ? "PO   10     50    100%" : "PO/ALC";
    {
        lv_area_t box = { ix + (large ? 20 : 7), iy + ih - (large ? 34 : 19), ix + iw / 2, iy + ih - 4 };
        lv_draw_label(layer, &lbl, &box);
    }
    lbl.align = LV_TEXT_ALIGN_RIGHT;
    lbl.text = large ? "SWR  1.0  1.5  2.0  3.0" : "SWR";
    {
        lv_area_t box = { ix + iw / 2, iy + ih - (large ? 34 : 19), ix + iw - (large ? 18 : 7), iy + ih - 4 };
        lv_draw_label(layer, &lbl, &box);
    }

    /* 5. Vintage tapered mechanical needle + cast shadow */
    {
        int p = st->pos < 0 ? 0 : st->pos > 1000 ? 1000 : st->pos;
        int ang10 = a0 * 10 + span * p / 100;
        lv_color_t n_main, n_tip;
        int has_tip = 0;

        if (is_dark) {
            if (st->needle == TS990_NEEDLE_RED)
                n_main = ui_c(0xEF4444), n_tip = ui_c(0xFF8A75), has_tip = 1;
            else if (st->needle == TS990_NEEDLE_BLACK)
                n_main = ui_c(0xE6ECF5), n_tip = n_main;
            else
                n_main = ui_c(0xD8E0EB), n_tip = ui_c(0xFF4A3D), has_tip = 1;
        } else {
            if (st->needle == TS990_NEEDLE_RED)
                n_main = ui_c(0xC8231A), n_tip = ui_c(0xE6392E), has_tip = 1;
            else if (st->needle == TS990_NEEDLE_BLACK)
                n_main = ui_c(0x171513), n_tip = n_main;
            else
                n_main = ui_c(0x1A1816), n_tip = ui_c(0xD92B21), has_tip = 1;
        }

        /* Cast shadow onto the curved dial face */
        int sh = large ? 3 : 2;
        int y_floor = iy + ih - 2;
        draw_needle(layer, cx, cy, r, y_floor, ang10, large, sh, sh, ui_c(0x000000), ui_c(0x000000), 0,
                    LV_OPA_30, 1);
        /* Main mechanical pointer */
        draw_needle(layer, cx, cy, r, y_floor, ang10, large, 0, 0, n_main, n_tip, has_tip, LV_OPA_COVER, 0);
    }

    /* 6. Domed black pivot hood at bottom center (drawn neatly inside glass window) */
    {
        int cr = large ? 16 : 10;
        lv_draw_rect_dsc_t rd;
        lv_area_t ca = { cx - cr, iy + ih - cr, cx + cr, iy + ih - 1 };

        lv_draw_rect_dsc_init(&rd);
        rd.radius = cr;
        rd.bg_opa = LV_OPA_COVER;
        rd.bg_color = ui_c(0x1C2128);
        rd.border_width = 1;
        rd.border_color = ui_c(0x586270);
        lv_draw_rect(layer, &rd, &ca);
    }
}

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

lv_obj_t *ui_ts990_meter_create(lv_obj_t *parent, int x, int y, int large)
{
    int w = large ? UI_TS990_LARGE_W : UI_TS990_COMPACT_W;
    int h = large ? UI_TS990_LARGE_H : UI_TS990_COMPACT_H;
    lv_obj_t *o = ui_box(parent, x, y, w, h);
    struct ts990_state *st = lv_malloc_zeroed(sizeof *st);

    st->large = large ? 1 : 0;
    st->theme = TS990_THEME_IVORY;
    st->needle = TS990_NEEDLE_BLACK_RED;
    lv_obj_set_user_data(o, st);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, on_draw, LV_EVENT_DRAW_MAIN, 0);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, st);
    return o;
}

void ui_ts990_meter_set_style(lv_obj_t *o, int theme, int needle)
{
    struct ts990_state *st = o ? lv_obj_get_user_data(o) : 0;

    if (!st)
        return;
    theme = theme >= 0 && theme < TS990_THEME_N ? theme : TS990_THEME_IVORY;
    needle = needle >= 0 && needle < TS990_NEEDLE_N ? needle : TS990_NEEDLE_BLACK_RED;
    if (st->theme != theme || st->needle != needle) {
        st->theme = theme;
        st->needle = needle;
        lv_obj_invalidate(o);
    }
}

void ui_ts990_meter_set(lv_obj_t *o, const struct ui_meter *m)
{
    struct ts990_state *st = o ? lv_obj_get_user_data(o) : 0;
    int want, prev_pos;

    if (!st || !m)
        return;
    want = meter_target_pos(m);
    st->target = want;
    prev_pos = st->pos;

    /* Damped moving-coil galvanometer ballistics (called at 10 Hz from radio_ui_update) */
    int err = want - st->pos;
    st->vel = (st->vel * 45 + err * 38) / 100;
    st->pos += st->vel;
    if (st->pos < 0) {
        st->pos = 0;
        st->vel = 0;
    } else if (st->pos > 1000) {
        st->pos = 1000;
        st->vel = 0;
    }
    /* Snap cleanly when nearly settled */
    if (err > -4 && err < 4 && st->vel > -3 && st->vel < 3) {
        st->pos = want;
        st->vel = 0;
    }

    if (st->pos != prev_pos || st->tx != (m->tx ? 1 : 0)) {
        st->tx = m->tx ? 1 : 0;
        lv_obj_invalidate(o);
    }
}
