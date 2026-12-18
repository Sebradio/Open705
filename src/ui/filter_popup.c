/* The filter popup (filter_popup.h): the graph on the left, the width,
 * twin PBT and shape on the right, the presets along the bottom. The graph
 * is one object drawn in its LV_EVENT_DRAW_MAIN_END handler, from the
 * view. */
#include "filter_popup.h"
#include "popup.h"
#include "theme.h"
#include "../modes/dsp_math.h"
#include <string.h>

/* the card: from under the status bar to the bottom of the screen */
#define X 8
#define Y 40
#define W 464
#define H 228
/* the graph, in the card */
#define GX 10
#define GY 32
#define GW 246
#define GH 142
#define PAD 12                          /* the plot inside the graph, left and right */
#define PLOT_TOP 30                     /* 0 dB, from the graph's top (the edges' figures above) */
#define PLOT_BOT 24                     /* the axis, from the graph's bottom (its figures under) */
#define DB_RANGE 60                     /* the plot's depth, dB */
/* the right column: a row each for WIDTH, PBT1, PBT2, SHAPE, the name
 * before the controls */
#define RX 264
#define CX 316                          /* the controls */
#define CW 138                          /* their width, to the card's edge less 10 */
#define STEP_W 34                       /* - and + */
#define ROW_Y 32
#define ROW_H 30
#define ROW_PITCH 36
/* the presets, and PBT CLR after them */
#define PRESET_Y (H - 44)
#define PRESET_W 54
#define PRESET_PITCH 58
#define CLR_X (10 + UI_FILTER_PRESETS * PRESET_PITCH)
#define CLR_W 56
_Static_assert(CX + CW == W - 10, "the controls to the card's edge");
_Static_assert(GX + GW + 8 <= RX, "the graph clear of the names");
_Static_assert(CLR_X + CLR_W + 8 <= W - 10 - UI_POPUP_RETURN_W, "PBT CLR clear of the return key");
_Static_assert(ROW_Y + 3 * ROW_PITCH + ROW_H + 8 <= PRESET_Y, "the rows clear of the presets");

#define C_GRAPH 0x06090E                /* the graph's ground */
#define C_GRID 0x1A222C
#define C_AXIS 0x3A4452

enum { F_WIDTH, F_PBT1, F_PBT2, F_N };  /* the rows with - and +; what MULTI turns */

static struct ui_filter_view view;
static struct ui_filter_cbs cbs;
static bool open_;
static int focus;
static lv_obj_t *graph, *name[F_N + 1], *val[F_N], *val_box[F_N], *step_t[F_N][2], *clr_t, *clr_l;
static lv_obj_t *shape_t[2], *shape_l[2], *preset_t[UI_FILTER_PRESETS], *preset_l[UI_FILTER_PRESETS];

/* "2.65k", "500": the width */
static void hz_text(char *b, int size, int hz)
{
    if (hz >= 1000 && hz % 1000 == 0)
        lv_snprintf(b, size, "%d.0k", hz / 1000);
    else if (hz >= 1000 && hz % 100 == 0)
        lv_snprintf(b, size, "%d.%dk", hz / 1000, hz % 1000 / 100);
    else if (hz >= 1000)
        lv_snprintf(b, size, "%d.%02dk", hz / 1000, hz % 1000 / 10);
    else
        lv_snprintf(b, size, "%d", hz);
}

/* The DSP's own low-pass for the view (src/dsp/filt.c, the same code on
 * the ARM): the receive machines shift the passband's middle to 0 and
 * low-pass there, half the width the cut-off (dsp/ssb.c; AM and FM about
 * the carrier, the same). So the response at audio @hz is the low-pass's
 * at the distance from the middle. */
static struct lp lp;

static void design(void)
{
    lp_design_shape(&lp, 0.5f * (float)(view.hi - view.lo), view.soft ? LP_SOFT : LP_SHARP);
}

/* the response at @hz, dB (0 .. -DB_RANGE) */
static int db_at(int hz)
{
    float p = lp_power(&lp, (float)hz - 0.5f * (float)(view.lo + view.hi)), db;

    if (p <= 1e-9f)
        return -DB_RANGE;
    db = 3.0103f * log2f_(p);           /* 10 log10 */
    return db < -DB_RANGE ? -DB_RANGE : db > 0.0f ? 0 : (int)db;
}

/* the graph's x of @hz (in the plot); its y of @db */
static int x_of(const lv_area_t *a, int hz)
{
    int x0 = a->x1 + PAD, x1 = a->x2 - PAD;

    return x0 + (int)((int64_t)(x1 - x0) * (hz - view.axis_lo) / (view.axis_hi - view.axis_lo));
}

static int y_of(const lv_area_t *a, int db)
{
    int top = a->y1 + PLOT_TOP, base = a->y2 - PLOT_BOT;

    return top + (base - top) * -db / DB_RANGE;
}

/* the axis' figures: every 500 Hz, 1 kHz, 2 kHz ... no more than seven */
static int tick_of(int span)
{
    static const int t[] = { 250, 500, 1000, 2000, 2500, 5000 };

    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (span / t[i] <= 6)
            return t[i];
    return 10000;
}

static void text_at(lv_layer_t *layer, const char *s, int x, int y, int w, lv_text_align_t al,
                    const lv_font_t *font, uint32_t colour)
{
    lv_draw_label_dsc_t d;
    lv_area_t a;

    lv_draw_label_dsc_init(&d);
    d.text = s;
    d.text_local = 1;                   /* drawn later: the text copied */
    d.font = font;
    d.color = ui_c(colour);
    d.align = al;
    a.x1 = al == LV_TEXT_ALIGN_CENTER ? x - w / 2 : al == LV_TEXT_ALIGN_RIGHT ? x - w : x;
    a.x2 = a.x1 + w;
    a.y1 = y;
    a.y2 = y + lv_font_get_line_height(font);
    lv_draw_label(layer, &d, &a);
}

static void vline(lv_layer_t *layer, int x, int y1, int y2, uint32_t colour, lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_area_t r = { x, y1, x, y2 };

    lv_draw_rect_dsc_init(&d);
    d.bg_color = ui_c(colour);
    d.bg_opa = opa;
    lv_draw_rect(layer, &d, &r);
}

static void hline(lv_layer_t *layer, int x1, int x2, int y, uint32_t colour)
{
    lv_draw_rect_dsc_t d;
    lv_area_t r = { x1, y, x2, y };

    lv_draw_rect_dsc_init(&d);
    d.bg_color = ui_c(colour);
    lv_draw_rect(layer, &d, &r);
}

static void draw_graph(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_line_dsc_t line;
    lv_area_t a;
    int top, base, tick, first, prev_y = 0;
    char b[16];

    lv_obj_get_coords(o, &a);
    top = a.y1 + PLOT_TOP;
    base = a.y2 - PLOT_BOT;
    if (view.axis_hi <= view.axis_lo)
        return;

    /* the grid: a line a tick, two across (-20, -40 dB), the axis */
    tick = tick_of(view.axis_hi - view.axis_lo);
    /* the first tick at or right of axis_lo (C's division rounds to 0) */
    first = view.axis_lo < 0 ? -(-view.axis_lo / tick * tick) : (view.axis_lo + tick - 1) / tick * tick;
    for (int hz = first; hz <= view.axis_hi; hz += tick) {
        int x = x_of(&a, hz), k = hz < 0 ? -hz : hz;

        vline(layer, x, top - 6, base, C_GRID, LV_OPA_COVER);
        if (k >= 1000)
            lv_snprintf(b, sizeof b, k % 1000 ? "%d.%dk" : "%dk", hz / 1000, k % 1000 / 100);
        else
            lv_snprintf(b, sizeof b, "%d", hz);
        text_at(layer, b, x, base + 5, 40, LV_TEXT_ALIGN_CENTER, &ui_font_semi_12, UI_DIM);
    }
    for (int db = -20; db > -DB_RANGE; db -= 20)
        hline(layer, a.x1 + PAD, a.x2 - PAD, y_of(&a, db), C_GRID);
    hline(layer, a.x1 + PAD, a.x2 - PAD, base, C_AXIS);

    /* the passband: filled under the response, then the response */
    lv_draw_line_dsc_init(&line);
    line.color = ui_c(UI_CYAN);
    line.width = 2;
    line.round_start = line.round_end = 1;
    for (int x = a.x1 + PAD; x <= a.x2 - PAD; x++) {
        int hz = view.axis_lo + (int)((int64_t)(view.axis_hi - view.axis_lo) * (x - a.x1 - PAD) /
                                      (lv_area_get_width(&a) - 2 * PAD));
        int y = y_of(&a, db_at(hz));

        if (y < base)
            vline(layer, x, y, base - 1, UI_CYAN, LV_OPA_30);
        if (x > a.x1 + PAD && (y < base || prev_y < base)) {
            line.p1.x = x - 1, line.p1.y = prev_y;
            line.p2.x = x, line.p2.y = y;
            lv_draw_line(layer, &line);
        }
        prev_y = y;
    }

    /* the carrier (amber); with the PBT turned, the edges at PBT 0 (dotted) */
    if (view.axis_lo <= 0 && view.axis_hi >= 0)
        vline(layer, x_of(&a, 0), top - 10, base, UI_AMBER, LV_OPA_COVER);
    if (view.pbt[0] || view.pbt[1])
        for (int k = 0; k < 2; k++) {
            int x = x_of(&a, k ? view.hi0 : view.lo0);

            for (int y = top; y < base; y += 6)
                vline(layer, x, y, y + 2, UI_DIM, LV_OPA_COVER);
        }

    /* the edges' figures over them: the low one ending before its edge,
     * the high one starting after its, so they never meet; inside the
     * plot (a figure that would leave it goes to the plot's end) */
    {
        const lv_font_t *f = &ui_font_semi_12;
        int y = top - 20, w, x;

        lv_snprintf(b, sizeof b, "%d", view.lo);
        w = lv_text_get_width(b, strlen(b), f, 0);
        x = x_of(&a, view.lo) - 3 - w;
        if (x < a.x1 + 4)
            x = a.x1 + 4;
        text_at(layer, b, x, y, w + 2, LV_TEXT_ALIGN_LEFT, f, UI_FG);
        lv_snprintf(b, sizeof b, "%d", view.hi);
        w = lv_text_get_width(b, strlen(b), f, 0);
        x = x_of(&a, view.hi) + 3;
        if (x + w > a.x2 - 4)
            x = a.x2 - 4 - w;
        text_at(layer, b, x, y, w + 2, LV_TEXT_ALIGN_LEFT, f, UI_FG);
    }
}

static bool has_pbt(void) { return view.pbt_max > 0; }
static bool can_width(void) { return view.step_hz > 0; }
static bool row_on(int k) { return k == F_WIDTH ? can_width() : has_pbt(); }

static void hide(lv_obj_t *o, bool hidden)
{
    if (hidden)
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void show(void)
{
    char b[16];

    if (!open_)
        return;
    design();
    if (!row_on(focus))
        focus = F_WIDTH;
    hz_text(b, sizeof b, view.hz);
    lv_label_set_text(val[F_WIDTH], b);
    for (int k = 0; k < 2; k++) {
        lv_snprintf(b, sizeof b, view.pbt[k] ? "%+d" : "0", view.pbt[k]);
        lv_label_set_text(val[F_PBT1 + k], b);
    }
    for (int k = 0; k < F_N; k++) {
        bool on = row_on(k);

        lv_obj_set_style_border_color(val_box[k], ui_c(on && focus == k ? UI_AMBER : UI_EDGE), 0);
        for (int s = 0; s < 2; s++)
            hide(step_t[k][s], !on);
        /* the PBT rows: left out where there is none (AM, FM); the width
         * shown, its - and + not, where there are presets only (FM) */
        if (k != F_WIDTH) {
            hide(name[k], !on);
            hide(val_box[k], !on);
        }
    }
    hide(clr_t, !has_pbt());
    ui_tile_style(clr_t, view.pbt[0] || view.pbt[1] ? UI_TILE_NORMAL : UI_TILE_OFF);
    lv_obj_set_style_text_color(clr_l, ui_c(view.pbt[0] || view.pbt[1] ? UI_FG : UI_FAINT), 0);
    for (int s = 0; s < 2; s++) {
        bool cur = view.soft == (s == 1);

        ui_tile_style(shape_t[s], !view.shape ? UI_TILE_OFF : cur ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_set_style_text_color(shape_l[s], ui_c(view.shape ? UI_FG : UI_FAINT), 0);
    }
    for (int i = 0; i < UI_FILTER_PRESETS; i++) {
        bool there = i < view.presets, off = there && view.preset[i] > view.max_hz && can_width();

        hide(preset_t[i], !there);
        if (!there)
            continue;
        hz_text(b, sizeof b, view.preset[i]);
        lv_label_set_text(preset_l[i], b);
        ui_tile_style(preset_t[i], off ? UI_TILE_OFF : view.preset[i] == view.hz ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_set_style_text_color(preset_l[i], ui_c(off ? UI_FAINT : UI_FG), 0);
    }
    lv_obj_invalidate(graph);
}

static void set(int hz, int pbt1, int pbt2, bool soft)
{
    if (cbs.set)
        cbs.set(hz, pbt1, pbt2, soft);
}

/* @steps of the width or a PBT. A PBT stops where the two would leave
 * less than 50 Hz between them, as the radio holds them (radio.c). */
static void step(int what, int steps)
{
    if (what == F_WIDTH && can_width()) {
        int hz = view.hz + steps * view.step_hz;

        hz = hz < view.min_hz ? view.min_hz : hz > view.max_hz ? view.max_hz : hz;
        set(hz, view.pbt[0], view.pbt[1], view.soft);
    } else if (what != F_WIDTH && has_pbt()) {
        int k = what - F_PBT1, other = view.pbt[!k], gap = (view.hz - 50) / view.pbt_step * view.pbt_step;
        int p = view.pbt[k] + steps * view.pbt_step;

        p = p < -view.pbt_max ? -view.pbt_max : p > view.pbt_max ? view.pbt_max : p;
        p = p < other - gap ? other - gap : p > other + gap ? other + gap : p;
        set(view.hz, k ? view.pbt[0] : p, k ? p : view.pbt[1], view.soft);
    }
}

static void on_step(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);   /* row << 1 | up */

    focus = v >> 1;
    step(v >> 1, v & 1 ? 1 : -1);
    show();
}

static void on_value(lv_event_t *e)
{
    focus = (int)(intptr_t)lv_event_get_user_data(e);
    show();
}

static void on_clr(lv_event_t *e)
{
    (void)e;
    set(view.hz, 0, 0, view.soft);
}

static void on_shape(lv_event_t *e)
{
    if (view.shape)
        set(view.hz, view.pbt[0], view.pbt[1], lv_event_get_user_data(e) != 0);
}

static void on_preset(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);

    if (i < view.presets && (!can_width() || view.preset[i] <= view.max_hz))
        set(view.preset[i], view.pbt[0], view.pbt[1], view.soft);
}

/* a tile: clickable, @cb with @arg, @text in the middle */
static lv_obj_t *tile_at(lv_obj_t *card, int x, int y, int w, int h, const char *text,
                         const lv_font_t *font, lv_event_cb_t cb, intptr_t arg, lv_obj_t **l)
{
    lv_obj_t *t = ui_box(card, x, y, w, h), *t_l;

    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, (void *)arg);
    ui_tile_style(t, UI_TILE_NORMAL);
    t_l = ui_text(t, font, UI_FG, text);
    lv_obj_align(t_l, LV_ALIGN_CENTER, 0, 0);
    if (l)
        *l = t_l;
    return t;
}

static void closed(void)
{
    open_ = false;                      /* the objects went with the card */
}

void ui_filter_popup_open(const struct ui_filter_view *v, const char *where,
                          const struct ui_filter_cbs *c)
{
    static const char *const names[F_N + 1] = { "WIDTH", "PBT1", "PBT2", "SHAPE" };
    lv_obj_t *card, *l;

    view = *v;
    cbs = *c;
    focus = F_WIDTH;
    card = ui_popup_open(X, Y, W, H, "FILTER", closed);
    open_ = true;

    l = ui_text(card, &ui_font_bold_16, UI_FG, v->mode);       /* beside the title */
    lv_obj_set_pos(l, 82, 8);
    if (where) {
        l = ui_text(card, &ui_font_semi_14, UI_DIM, where);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 8);
    }

    graph = ui_box(card, GX, GY, GW, GH);
    ui_panel_style(graph, 5, C_GRAPH, C_GRAPH, UI_EDGE);
    lv_obj_add_event_cb(graph, draw_graph, LV_EVENT_DRAW_MAIN_END, 0);

    for (int k = 0; k <= F_N; k++) {
        int y = ROW_Y + k * ROW_PITCH;

        name[k] = ui_text(card, &ui_font_semi_12, UI_DIM, names[k]);
        lv_obj_set_pos(name[k], RX, y + (ROW_H - 15) / 2);
        if (k == F_N)
            break;
        step_t[k][0] = tile_at(card, CX, y, STEP_W, ROW_H, "-", &ui_font_bold_18, on_step, k << 1, 0);
        step_t[k][1] = tile_at(card, CX + CW - STEP_W, y, STEP_W, ROW_H, "+", &ui_font_bold_18,
                               on_step, k << 1 | 1, 0);
        val_box[k] = ui_box(card, CX + STEP_W + 4, y, CW - 2 * STEP_W - 8, ROW_H);
        ui_panel_style(val_box[k], 5, C_GRAPH, C_GRAPH, UI_EDGE);
        lv_obj_set_style_border_width(val_box[k], 2, 0);
        lv_obj_add_flag(val_box[k], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(val_box[k], on_value, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        val[k] = ui_text(val_box[k], &ui_font_bold_16, UI_FG, "");
        lv_obj_align(val[k], LV_ALIGN_CENTER, 0, 0);
    }
    for (int s = 0; s < 2; s++)
        shape_t[s] = tile_at(card, CX + s * (CW / 2 + 2), ROW_Y + F_N * ROW_PITCH, CW / 2 - 2, ROW_H,
                             s ? "SOFT" : "SHARP", &ui_font_bold_16, on_shape, s, &shape_l[s]);
    for (int i = 0; i < UI_FILTER_PRESETS; i++)
        preset_t[i] = tile_at(card, 10 + i * PRESET_PITCH, PRESET_Y, PRESET_W, 36, "",
                              &ui_font_bold_16, on_preset, i, &preset_l[i]);
    clr_t = tile_at(card, CLR_X, PRESET_Y, CLR_W, 36, "PBT\nCLR", &ui_font_semi_12, on_clr, 0, &clr_l);
    lv_obj_set_style_text_align(clr_l, LV_TEXT_ALIGN_CENTER, 0);
    show();
}

void ui_filter_popup_refresh(const struct ui_filter_view *v)
{
    view = *v;
    show();
}

bool ui_filter_popup_is_open(void)
{
    return open_;
}

void ui_filter_popup_turn(int steps)
{
    if (open_) {
        step(focus, steps);
        show();
    }
}

void ui_filter_popup_push(void)
{
    if (!open_)
        return;
    do
        focus = (focus + 1) % F_N;
    while (!row_on(focus));
    show();
}
