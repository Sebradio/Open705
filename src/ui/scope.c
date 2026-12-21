/* The spectrum scope and waterfall, in the stock IC-705's look (scope.h).
 *
 * The two pictures are LVGL canvases over our own RGB565 buffers, and this
 * file writes their pixels directly: a spectrum line is 480 columns, each a
 * vertical run of background or grid, then the fill, with the peak hold
 * over it; LVGL drawing that as polygons would cost far more. Things that
 * do not scroll with the waterfall (the marker over it, the labels, the
 * header) are LVGL objects on top.
 *
 * Colours from a photo of the stock screen (centre mode, 7 MHz): black
 * spectrum, grey grid, light grey fill, orange peak hold, blue waterfall
 * with light blue to white signals, white station line. */
#include "lib.h"
#include "scope.h"
#include "theme.h"

#define W   480
#define HH  UI_SCOPE_HEAD_H
#define MAXR UI_SCOPE_ROWS_MAX
#define SH  (s->sh)                     /* the spectrum's rows now (0: not shown) */
#define WH  (s->wh)                     /* the waterfall's */
#define SY  HH                          /* the spectrum's top */
#define WY  (HH + SH)                   /* the waterfall's */
#define AY  (HH + SH + WH)              /* the axis' */
#define COLS 10                         /* grid: 10 columns ... */
#define ROWS 6                          /* ... and 6 rows of 10 dB */

/* the peak hold: a column's highest level stays HOLD_LINES lines (about
 * 3 s at 10 lines a second), then sinks PEAK_DECAY a line */
#define HOLD_LINES 30
#define PEAK_DECAY 3

#define RGB565(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))

#define C_BG     0x000000
#define C_FRAME  0x4A5058               /* the frame round the spectrum and waterfall */
#define C_GRID   0x404040
#define C_FILL   0xCDCDDE               /* the sweep */
#define C_TOP    0xF4F4FF               /* its top pixel */
#define C_PEAK   0xFF7028               /* the peak hold */
#define C_MARK   0xFFFFFF               /* the station, CENTER */
#define C_MARK_F 0x30D050               /* the station, FIX (stock: green, dashed) */
#define C_HEAD   0x1C1C20               /* the header strip */

static uint16_t spec_px[W * MAXR] __attribute__((aligned(4)));
static uint16_t wf_px[W * MAXR] __attribute__((aligned(4)));

struct scope {
    lv_obj_t *spec, *wf, *frame, *note, *marker_wf, *peak_lbl, *spot[UI_SCOPE_SPOTS];
    lv_obj_t *mode, *grid, *edge[2], *axis[COLS - 1], *tick[COLS - 1];
    void (*mode_cb)(void);
    uint32_t centre, span, tuned;
    bool fixed;
    uint32_t spot_hz[UI_SCOPE_SPOTS];
    int nspots;
    uint8_t last[W];                    /* the newest line, resampled */
    uint8_t peak[W], hold[W];           /* the peak hold; lines left before it sinks */
    int have_data;
    uint16_t lut[256];                  /* waterfall: level -> colour */
    int sh, wh;                         /* the pictures' rows now */
    int y, h, expd_y;                   /* the geometry (ui_scope_set_geometry) */
    bool expd;
    enum ui_scope_show show;
    struct ui_scope_cfg cfg;
    uint8_t wf_div;
};

/* ------------------------------------------------------------ colours */

static uint32_t blend(uint32_t a, uint32_t b, int alpha)   /* @a over @b, 0..255 */
{
    uint32_t c = 0;

    for (int sh = 0; sh <= 16; sh += 8)
        c |= (((a >> sh & 0xFF) * (uint32_t)alpha + (b >> sh & 0xFF) * (uint32_t)(255 - alpha)) / 255)
             << sh;
    return c;
}

static uint16_t to565(uint32_t c)
{
    return RGB565(c >> 16 & 0xFF, c >> 8 & 0xFF, c & 0xFF);
}

/* 6 waterfall palettes (0 Icom Blue, 1 Fire, 2 Rainbow, 3 Green, 4 Amber, 5 Mono) */
static void make_lut(struct scope *s)
{
    static const struct { int at; uint32_t c; } pals[6][6] = {
        { { 0, 0x0C1490 }, { 60, 0x1A2CC8 }, { 110, 0x2A56EC }, { 160, 0x40B4F8 }, { 210, 0xB4F4FF }, { 255, 0xFFFFFF } },
        { { 0, 0x040418 }, { 55, 0x200860 }, { 110, 0xA81820 }, { 165, 0xF06810 }, { 215, 0xFFE840 }, { 255, 0xFFFFFF } },
        { { 0, 0x081068 }, { 55, 0x1060D8 }, { 110, 0x18C8A0 }, { 165, 0x90E820 }, { 215, 0xFF9810 }, { 255, 0xFF2828 } },
        { { 0, 0x041008 }, { 60, 0x0A3818 }, { 115, 0x187828 }, { 170, 0x30C848 }, { 220, 0x98FF98 }, { 255, 0xFFFFFF } },
        { { 0, 0x100802 }, { 60, 0x401E06 }, { 115, 0x8C480C }, { 170, 0xE08C18 }, { 220, 0xFFD868 }, { 255, 0xFFF8E0 } },
        { { 0, 0x060608 }, { 60, 0x282830 }, { 115, 0x5C5C68 }, { 170, 0x9E9EA8 }, { 220, 0xD8D8E0 }, { 255, 0xFFFFFF } },
    };
    const int p = s->cfg.wf_pal < 6 ? s->cfg.wf_pal : 0;

    for (int i = 0; i < 256; i++) {
        int k = 0;

        while (pals[p][k + 1].at < i)
            k++;
        s->lut[i] = to565(blend(pals[p][k + 1].c, pals[p][k].c,
                                (i - pals[p][k].at) * 255 / (pals[p][k + 1].at - pals[p][k].at)));
    }
}

/* ------------------------------------------------------------ geometry */

/* x of @hz in the window; may be outside 0..W-1 */
static int x_of(const struct scope *s, uint32_t hz)
{
    int64_t d = (int64_t)hz - ((int64_t)s->centre - s->span / 2);

    if (!s->span)
        return -1;
    return (int)(d * W / (int64_t)s->span);
}

/* the row of a level 0..255: 0 the bottom row, 255 the top */
static int y_of(const struct scope *s, int level)
{
    return SH - 1 - level * (SH - 1) / 255;
}

/* --------------------------------------------------------------- drawing */

/* a thin line from row @a to row @b in column @x (inclusive, any order) */
static void column(const struct scope *s, int x, int a, int b, uint16_t c)
{
    if (a > b) {
        int t = a;

        a = b, b = t;
    }
    for (int y = a; y <= b && y < SH; y++)
        if (y >= 0)
            spec_px[y * W + x] = c;
}

static void draw_spectrum(struct scope *s)
{
    static const uint32_t fill_c[6] = { C_FILL, 0x2898C8, 0x28A848, 0xD89020, 0x3878E8, 0xE0E4EC };
    static const uint32_t top_c[6]  = { C_TOP,  0x90EEFF, 0x90FF98, 0xFFE070, 0xA0C8FF, 0xFFFFFF };
    int ci = s->cfg.spec_col < 6 ? s->cfg.spec_col : 0;
    int line_only = s->cfg.spec_line != 0;
    uint16_t bg = to565(C_BG), grid = to565(C_GRID), fill = to565(fill_c[ci]), top = to565(top_c[ci]);
    uint16_t peak = to565(C_PEAK), mark = to565(s->fixed ? C_MARK_F : C_MARK);
    int mx = x_of(s, s->tuned), prev = -1, prev_t = -1;

    for (int x = 0; x < W; x++) {
        int t = s->have_data ? y_of(s, s->last[x]) : SH;
        int gx = x && x % (W / COLS) == 0;
        uint16_t *p = &spec_px[x];

        for (int y = 0; y < SH; y++, p += W) {
            if (!line_only && y > t)
                *p = fill;
            else if (y == t)
                *p = top;
            else if (gx || (y && (y * ROWS) % SH < ROWS))
                *p = grid;
            else
                *p = bg;
        }
        if (line_only && s->have_data) {
            column(s, x, prev_t < 0 ? t : prev_t, t, top);
            prev_t = t;
        }
    }
    /* the station: a line, dashed in FIX */
    if (mx >= 0 && mx < W)
        for (int y = 0; y < SH; y++)
            if (!s->fixed || y % 6 < 4)
                spec_px[y * W + mx] = mark;
    /* the peak hold over it all, joined from column to column */
    if (s->have_data && !s->cfg.peak_off)
        for (int x = 0; x < W; x++) {
            int y = y_of(s, s->peak[x]);

            column(s, x, prev < 0 ? y : prev, y, peak);
            prev = y;
        }
    lv_obj_invalidate(s->spec);
}

/* the peak hold after a new line */
static void hold_peaks(struct scope *s)
{
    for (int x = 0; x < W; x++) {
        if (s->last[x] >= s->peak[x]) {
            s->peak[x] = s->last[x];
            s->hold[x] = HOLD_LINES;
        } else if (s->hold[x]) {
            s->hold[x]--;
        } else {
            int v = s->peak[x] - PEAK_DECAY;

            s->peak[x] = (uint8_t)(v > s->last[x] ? v : s->last[x]);
        }
    }
}

static void place_marker(struct scope *s)
{
    int mx = x_of(s, s->tuned);

    lv_obj_set_style_bg_color(s->marker_wf, ui_c(s->fixed ? C_MARK_F : C_MARK), 0);
    if (mx >= 0 && mx < W) {
        lv_obj_set_x(s->marker_wf, mx);
        lv_obj_remove_flag(s->marker_wf, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s->marker_wf, LV_OBJ_FLAG_HIDDEN);
    }
}

/* the spots: each label above its signal's level in the newest line */
static void place_spots(struct scope *s)
{
    for (int i = 0; i < UI_SCOPE_SPOTS; i++) {
        int x = i < s->nspots ? x_of(s, s->spot_hz[i]) : -1;
        int w, y;

        if (x < 0 || x >= W) {
            lv_obj_add_flag(s->spot[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_update_layout(s->spot[i]);
        w = lv_obj_get_width(s->spot[i]);
        y = SH ? SY + y_of(s, s->have_data ? s->last[x] : 0) - 17 : WY + 1;
        if (y < SY + 1)
            y = SY + 1;
        lv_obj_set_pos(s->spot[i], x - w / 2 < 0 ? 0 : x - w / 2 > W - w ? W - w : x - w / 2, y);
        lv_obj_remove_flag(s->spot[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/* "3.2M", "16M", "50k", "2.5k", "500" */
static void khz_text(char *buf, int size, uint32_t hz)
{
    if (hz >= 1000000 && hz % 1000000)
        lv_snprintf(buf, size, "%lu.%luM", (unsigned long)(hz / 1000000),
                    (unsigned long)(hz % 1000000 / 100000));
    else if (hz >= 1000000)
        lv_snprintf(buf, size, "%luM", (unsigned long)(hz / 1000000));
    else if (hz >= 1000 && hz % 1000)
        lv_snprintf(buf, size, "%lu.%luk", (unsigned long)(hz / 1000), (unsigned long)(hz % 1000 / 100));
    else if (hz >= 1000)
        lv_snprintf(buf, size, "%luk", (unsigned long)(hz / 1000));
    else
        lv_snprintf(buf, size, "%lu", (unsigned long)hz);
}

/* @hz in MHz with @d decimals (rounded), "7.150" */
static void mhz_text(char *buf, int size, uint32_t hz, int d)
{
    uint32_t unit = 1, v;

    for (int i = d; i < 6; i++)
        unit *= 10;
    v = (hz + unit / 2) / unit;
    if (!d) {
        lv_snprintf(buf, size, "%lu", (unsigned long)v);
        return;
    }
    {
        uint32_t p = 1;

        for (int i = 0; i < d; i++)
            p *= 10;
        lv_snprintf(buf, size, "%lu.%0*lu", (unsigned long)(v / p), d, (unsigned long)(v % p));
    }
}

/* the header's chip and grid text, the corners, the axis */
static void place_labels(struct scope *s)
{
    uint32_t step = s->span / COLS, lo = s->centre - s->span / 2;
    int d = step >= 1000000 ? 1 : step >= 10000 ? 2 : step >= 1000 ? 3 : 4;
    /* CENTER, but the window pushed off the station by the edge of what
     * the ADC sees (0 .. 32.256 MHz, drivers/radio.c): the station's side
     * shown by an arrow, the corners the edges' frequencies as in FIX */
    bool pushed = !s->fixed && s->span && s->tuned != s->centre;
    char a[16], b[24];

    lv_label_set_text(s->mode, s->fixed ? "FIX" : !pushed ? "CENTER"
                      : s->tuned < s->centre ? "<CENTER" : "CENTER>");
    khz_text(a, sizeof a, step);
    lv_snprintf(b, sizeof b, "Grid  %s/10dB", a);
    lv_label_set_text(s->grid, s->span ? b : "");
    lv_obj_update_layout(s->grid);              /* the chip just left of the grid text */
    lv_obj_align_to(s->mode, s->grid, LV_ALIGN_OUT_LEFT_MID, -8, 0);

    if (!s->span) {
        lv_label_set_text(s->edge[0], "");
        lv_label_set_text(s->edge[1], "");
    } else if (s->fixed || pushed) {            /* the edges, as stock in FIX */
        mhz_text(a, sizeof a, lo, 3);
        lv_label_set_text(s->edge[0], a);
        mhz_text(a, sizeof a, lo + s->span, 3);
        lv_label_set_text(s->edge[1], a);
    } else {                                    /* half the span either side */
        khz_text(a, sizeof a, s->span / 2);
        lv_label_set_text_fmt(s->edge[0], "-%s", a);
        lv_label_set_text_fmt(s->edge[1], "+%s", a);
    }

    for (int k = 0; k < COLS - 1; k++) {
        int x = W * (k + 1) / COLS;

        if (!s->span) {
            lv_label_set_text(s->axis[k], "");
            continue;
        }
        mhz_text(a, sizeof a, lo + step * (uint32_t)(k + 1), d);
        lv_label_set_text(s->axis[k], a);
        lv_obj_update_layout(s->axis[k]);
        lv_obj_set_x(s->axis[k], x - lv_obj_get_width(s->axis[k]) / 2);
    }
}

/* ---------------------------------------------------------------- public */

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

static void on_mode(lv_event_t *e)
{
    struct scope *s = lv_event_get_user_data(e);

    if (s->mode_cb)
        s->mode_cb();
}

static lv_obj_t *canvas(lv_obj_t *parent, int y, uint16_t *px, int h)
{
    lv_obj_t *c = lv_canvas_create(parent);

    lv_obj_remove_style_all(c);
    lv_canvas_set_buffer(c, px, W, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(c, 0, y);
    return c;
}

static lv_obj_t *label(lv_obj_t *parent, uint32_t colour, const char *text)
{
    return ui_text(parent, &ui_font_semi_10, colour, text);   /* small, as stock's */
}

/* Size and place everything for s->y/h/expd_y, s->expd and s->show: the
 * rows between the header and the axis go to the spectrum and the
 * waterfall (both: the spectrum a little more, as before: 50 to 37), or
 * all to one of them */
static void relayout(lv_obj_t *o, struct scope *s)
{
    int top = s->expd && s->expd_y ? s->expd_y : s->y;
    int h = s->y + s->h - top, rows = h - HH - UI_SCOPE_AXIS_H;

    if (rows > 2 * MAXR)
        rows = 2 * MAXR;
    if (rows < 2)
        rows = 2;
    static const int spec_pct[3] = { 57, 35, 70 };
    int sp = spec_pct[s->cfg.wf_ratio < 3 ? s->cfg.wf_ratio : 0];

    s->sh = s->show == UI_SCOPE_WATERFALL ? 0 : s->show == UI_SCOPE_SPECTRUM ? rows : rows * sp / 100;
    s->wh = rows - s->sh;
    if (s->sh > MAXR)
        s->sh = MAXR;
    if (s->wh > MAXR)
        s->wh = MAXR;
    lv_obj_set_pos(o, 0, top);
    lv_obj_set_size(o, W, HH + SH + WH + UI_SCOPE_AXIS_H);

    /* the canvases keep their buffers' stride, W: a new height only shows
     * more or fewer of the same rows (the waterfall keeps its history) */
    lv_canvas_set_buffer(s->spec, spec_px, W, SH ? SH : 1, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_y(s->spec, SY);
    if (SH)
        lv_obj_remove_flag(s->spec, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s->spec, LV_OBJ_FLAG_HIDDEN);
    lv_canvas_set_buffer(s->wf, wf_px, W, WH ? WH : 1, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_y(s->wf, WY);
    if (WH)
        lv_obj_remove_flag(s->wf, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s->wf, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(s->marker_wf, WY);
    lv_obj_set_height(s->marker_wf, WH ? WH : 1);
    lv_obj_set_pos(s->frame, 0, 0);     /* round it all: the header, the pictures, the frequencies */
    lv_obj_set_height(s->frame, HH + SH + WH + UI_SCOPE_AXIS_H);
    lv_obj_set_y(s->edge[0], SY);
    lv_obj_align(s->edge[1], LV_ALIGN_TOP_RIGHT, -3, SY);
    for (int k = 0; k < COLS - 1; k++) {
        lv_obj_set_y(s->tick[k], AY);
        lv_obj_set_y(s->axis[k], AY + 2);
    }
    lv_obj_align(s->note, LV_ALIGN_TOP_MID, 0, HH + (SH + WH) / 2 - 8);
    place_marker(s);
    place_spots(s);
    draw_spectrum(s);
}

lv_obj_t *ui_scope_create(lv_obj_t *parent, int y)
{
    lv_obj_t *o = ui_box(parent, 0, y, W, UI_SCOPE_HEIGHT);
    struct scope *s = lv_malloc_zeroed(sizeof *s);
    lv_obj_t *h, *l;

    lv_obj_set_user_data(o, s);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, s);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, ui_c(C_BG), 0);
    make_lut(s);

    /* the header: PEAK, the title, CENTER / FIX (a touch switches), the grid */
    h = ui_box(o, 0, 0, W, HH);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(h, ui_c(C_HEAD), 0);
    s->peak_lbl = l = label(h, C_PEAK, "PEAK");
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(l, ui_c(0x3A3A40), 0);
    lv_obj_set_style_radius(l, 2, 0);
    lv_obj_set_style_pad_hor(l, 4, 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);
    l = label(h, UI_FG, "SPECTRUM SCOPE");
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    s->mode = label(h, 0xDCEBFF, "CENTER");
    lv_obj_set_style_bg_opa(s->mode, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s->mode, ui_c(0x1E508C), 0);
    lv_obj_set_style_radius(s->mode, 3, 0);
    lv_obj_set_style_pad_hor(s->mode, 6, 0);
    lv_obj_set_ext_click_area(s->mode, 8);
    lv_obj_add_flag(s->mode, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s->mode, on_mode, LV_EVENT_CLICKED, s);
    s->grid = label(h, UI_FG, "");
    lv_obj_align(s->grid, LV_ALIGN_RIGHT_MID, -4, 0);

    s->y = y, s->h = UI_SCOPE_HEIGHT;
    s->sh = s->wh = 1;                  /* until relayout() */
    s->spec = canvas(o, SY, spec_px, 1);
    s->wf = canvas(o, WY, wf_px, 1);
    s->edge[0] = label(o, UI_FG, "");
    lv_obj_set_pos(s->edge[0], 3, SY);
    s->edge[1] = label(o, UI_FG, "");
    lv_obj_align(s->edge[1], LV_ALIGN_TOP_RIGHT, -3, SY);
    /* a frame round the whole scope (header, spectrum, waterfall, the
     * frequencies under them), as stock's */
    s->frame = ui_box(o, 0, SY, W, 1);
    lv_obj_set_style_border_width(s->frame, 1, 0);
    lv_obj_set_style_border_color(s->frame, ui_c(C_FRAME), 0);
    lv_obj_remove_flag(s->frame, LV_OBJ_FLAG_CLICKABLE);
    {                                   /* ... and a line between the header and the spectrum */
        lv_obj_t *l = ui_box(o, 0, SY - 1, W, 1);

        lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(l, ui_c(C_FRAME), 0);
        lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    }
    s->marker_wf = ui_box(o, 0, WY, 1, WH);
    lv_obj_set_style_bg_opa(s->marker_wf, LV_OPA_COVER, 0);
    lv_obj_add_flag(s->marker_wf, LV_OBJ_FLAG_HIDDEN);

    /* the axis: a tick and a frequency under each grid line */
    for (int k = 0; k < COLS - 1; k++) {
        lv_obj_t *t = s->tick[k] = ui_box(o, W * (k + 1) / COLS, AY, 1, 3);

        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(t, ui_c(0xA0A0A0), 0);
        s->axis[k] = label(o, 0xDCDCDC, "");
        lv_obj_set_y(s->axis[k], AY + 2);
    }
    for (int i = 0; i < UI_SCOPE_SPOTS; i++) {
        s->spot[i] = label(o, UI_BG0, "");
        lv_obj_set_style_bg_opa(s->spot[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(s->spot[i], 2, 0);
        lv_obj_set_style_pad_hor(s->spot[i], 3, 0);
        lv_obj_set_style_pad_ver(s->spot[i], 1, 0);
        lv_obj_add_flag(s->spot[i], LV_OBJ_FLAG_HIDDEN);
    }
    s->note = ui_text(o, &ui_font_semi_12, 0xB4C8FF, "");
    for (int i = 0; i < W * MAXR; i++)
        wf_px[i] = s->lut[0];
    place_labels(s);
    relayout(o, s);
    ui_scope_clear(o, 0);
    return o;
}

void ui_scope_set_geometry(lv_obj_t *o, int y, int h, int expd_y)
{
    struct scope *s = lv_obj_get_user_data(o);

    s->y = y, s->h = h, s->expd_y = expd_y;
    relayout(o, s);
}

void ui_scope_set_view(lv_obj_t *o, bool expd, enum ui_scope_show show)
{
    struct scope *s = lv_obj_get_user_data(o);

    if (expd == s->expd && show == s->show)
        return;
    s->expd = expd, s->show = show < UI_SCOPE_SHOWS ? show : UI_SCOPE_BOTH;
    relayout(o, s);
}

void ui_scope_set_config(lv_obj_t *o, const struct ui_scope_cfg *cfg)
{
    struct scope *s = lv_obj_get_user_data(o);
    int pal_chg, ratio_chg;

    if (!cfg || !memcmp(&s->cfg, cfg, sizeof *cfg))
        return;
    pal_chg = s->cfg.wf_pal != cfg->wf_pal;
    ratio_chg = s->cfg.wf_ratio != cfg->wf_ratio;
    s->cfg = *cfg;
    if (s->peak_lbl) {
        if (s->cfg.peak_off)
            lv_obj_add_flag(s->peak_lbl, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_remove_flag(s->peak_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    if (pal_chg) {
        make_lut(s);
        for (int i = 0; i < W * MAXR; i++)
            wf_px[i] = s->lut[0];
        lv_obj_invalidate(s->wf);
    }
    if (ratio_chg)
        relayout(o, s);
    else
        draw_spectrum(s);
}

void ui_scope_set_span(lv_obj_t *o, uint32_t centre, uint32_t span, bool fixed)
{
    struct scope *s = lv_obj_get_user_data(o);

    if (centre == s->centre && span == s->span && fixed == s->fixed)
        return;
    s->centre = centre, s->span = span, s->fixed = fixed;
    memset(s->peak, 0, sizeof s->peak);         /* the old peaks were elsewhere */
    memset(s->hold, 0, sizeof s->hold);
    place_labels(s);
    place_marker(s);
    place_spots(s);
    draw_spectrum(s);
}

void ui_scope_set_tuning(lv_obj_t *o, uint32_t hz)
{
    struct scope *s = lv_obj_get_user_data(o);

    if (hz == s->tuned)
        return;
    s->tuned = hz;
    place_marker(s);
    place_labels(s);                    /* CENTER: pushed or not */
    draw_spectrum(s);
}

void ui_scope_set_spots(lv_obj_t *o, const struct ui_spot *spots, int n)
{
    struct scope *s = lv_obj_get_user_data(o);

    s->nspots = n > UI_SCOPE_SPOTS ? UI_SCOPE_SPOTS : n;
    for (int i = 0; i < s->nspots; i++) {
        s->spot_hz[i] = spots[i].hz;
        lv_label_set_text(s->spot[i], spots[i].text);
        lv_obj_set_style_bg_color(s->spot[i], ui_c(spots[i].colour), 0);
    }
    place_spots(s);
}

void ui_scope_on_mode_tap(lv_obj_t *o, void (*cb)(void))
{
    struct scope *s = lv_obj_get_user_data(o);

    s->mode_cb = cb;
}

void ui_scope_push(lv_obj_t *o, const uint8_t *levels, int n)
{
    struct scope *s = lv_obj_get_user_data(o);
    int ref_off = (int)s->cfg.ref_db * 4;
    int speed_div = s->cfg.wf_speed == 2 ? 4 : s->cfg.wf_speed == 1 ? 2 : 1;

    if (n <= 0)
        return;
    for (int x = 0; x < W; x++) {
        int v = (int)levels[x * n / W] + ref_off;
        s->last[x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    if (!s->have_data) {
        s->have_data = 1;
        lv_obj_add_flag(s->note, LV_OBJ_FLAG_HIDDEN);
    }
    hold_peaks(s);
    draw_spectrum(s);
    if (++s->wf_div >= speed_div) {
        s->wf_div = 0;
        /* the waterfall one line down, the new line on top: every row the
         * buffer has, so a taller waterfall later shows its history */
        memmove(&wf_px[W], wf_px, sizeof wf_px - W * sizeof wf_px[0]);
        for (int x = 0; x < W; x++)
            wf_px[x] = s->lut[s->last[x]];
        lv_obj_invalidate(s->wf);
    }
    place_spots(s);
}

void ui_scope_clear(lv_obj_t *o, const char *note)
{
    struct scope *s = lv_obj_get_user_data(o);

    s->have_data = 0;
    memset(s->peak, 0, sizeof s->peak);
    memset(s->hold, 0, sizeof s->hold);
    for (int i = 0; i < W * MAXR; i++)
        wf_px[i] = s->lut[0];
    lv_obj_invalidate(s->wf);
    draw_spectrum(s);
    lv_label_set_text(s->note, note ? note : "NO SCOPE DATA");
    lv_obj_remove_flag(s->note, LV_OBJ_FLAG_HIDDEN);
    place_spots(s);
}
