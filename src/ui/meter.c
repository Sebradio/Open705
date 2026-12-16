/* The bar meter, drawn in its LV_EVENT_DRAW_MAIN handler.
 *
 * As the stock screen's: one bar, BAR_H high from BX0 to the right edge
 * less a margin, between two scales: S over it, with its rule and ticks,
 * and a lower one (Po, SWR, ALC, COMP, VD, ID, a touch picks) under it.
 * Each scale is a tag ("S", "Po"), figures at their marks. A reading
 * becomes a position 0..1000 along the bar; the bar is lit up to it, in
 * the scale's colour, red from the scale's red mark on. The bar is a comb:
 * SEG_W wide segments SEG_P apart, the unlit ones dark. */
#include "meter.h"
#include "theme.h"

#define W      UI_METER_WIDTH
#define H      UI_METER_HEIGHT
#define BX0    24                       /* the bars' left end (the tag before it) */
#define BX0_C  36                       /* ... the compact meter's ("S/SWR" before it) */
#define BX1(a) (lv_area_get_width(a) - 6)  /* ... and right end (the width is the layout's) */
#define ROW_H  13                       /* a row of figures (the font's line) */
#define FIG_UP (-1)                     /* the rows from the meter's top: the S figures (baseline 9), */
#define RULE_UP 12                      /* the rule under them, ticks up, */
#define BAR_Y  15                       /* the bar, 2 px clear of either rule, */
#define BAR_H  4
#define RULE_LOW 21                     /* the lower rule, ticks up to the bar, */
#define FIG_LOW 22                      /* the lower figures (cap top 25) */
#define LINE   0x787E88                 /* the rules and ticks, dim grey */
#define LINE_R 0xA03838                 /* ... past the red mark */
#define SEG_W  2                        /* a segment of the bar, and its pitch */
#define SEG_P  3
#define S_BLUE 0x3C78DC                 /* the signal's segments, mid blue as stock's */
#define DARK   0x283240                 /* a bar's unlit part */

struct mark {
    const char *text;                   /* "": a tick only */
    int pos;                            /* 0..1000 */
};

struct scale {
    const char *tag;
    struct mark marks[8];
    int n;
    uint32_t colour;
    int red;                            /* lit past this: red (1001: never) */
};

/* the scales: the signal, then the lower ones in their order */
static const struct scale s_scale = {
    "S", { { "1", 0 }, { "3", 125 }, { "5", 250 }, { "7", 375 }, { "9", 500 },
           { "+20", 700 }, { "+40", 850 }, { "+60", 1000 } }, 8, S_BLUE, 501,
};
static const struct scale lower[UI_METER_LOWER_COUNT] = {
    [UI_METER_PO]   = { "Po", { { "0", 0 }, { "2.5", 250 }, { "5", 500 }, { "10W", 1000 } },
                        4, UI_AMBER, 1001 },
    [UI_METER_SWR]  = { "SWR", { { "1", 0 }, { "1.5", 200 }, { "2", 333 }, { "3", 500 }, { "5", 805 } },
                        5, UI_CYAN, 333 },
    [UI_METER_ALC]  = { "ALC", { { "0", 0 }, { "", 250 }, { "", 500 }, { "MAX", 1000 } },
                        4, UI_CYAN, 1001 },
    [UI_METER_COMP] = { "CMP", { { "0", 0 }, { "10", 500 }, { "20dB", 1000 } }, 3, UI_CYAN, 1001 },
    [UI_METER_VD]   = { "VD", { { "5", 0 }, { "10", 500 }, { "15V", 1000 } }, 3, UI_CYAN, 1001 },
    [UI_METER_ID]   = { "ID", { { "0", 0 }, { "1", 250 }, { "2", 500 }, { "3", 750 }, { "4A", 1000 } },
                        5, UI_CYAN, 751 },
};

/* the compact meter's S scale: figures to S9, ticks only past it, as stock's */
static const struct scale s_small = {
    "S", { { "1", 0 }, { "3", 125 }, { "5", 250 }, { "7", 375 }, { "9", 500 },
           { "", 700 }, { "", 850 }, { "", 1000 } }, 8, S_BLUE, 501,
};

static int last_lower = UI_METER_PO;    /* the scale shown, kept across rebuilds of the screen */

struct meter {
    bool compact;                       /* the enlarged scope's: S over the bar only */
    int lower;                          /* the lower scale's quantity */
    bool tx;
    int up, low;                        /* the bars, 0..1000, -1 dark */
};

static int clamp(int p)
{
    return p < 0 ? 0 : p > 1000 ? 1000 : p;
}

/* the signal: S1..S9 over 0..500, then +20 at 700, +40 850, +60 1000 (room
 * for the figures over S9 on a short meter) */
static int s_pos(int db)
{
    if (db == UI_METER_S_NONE)
        return -1;
    if (db <= -48) return 0;
    if (db <= 0)   return (db + 48) * 500 / 48;
    if (db <= 20)  return 500 + db * 10;
    if (db <= 40)  return 700 + (db - 20) * 150 / 20;
    return clamp(850 + (db - 40) * 150 / 20);
}

/* SWR from |G| x 1023, along stock's scale [FW 0x20302D80]: 1.5 at a
 * fifth, 2 at a third, 3 at half, 5 at 0.8, infinity at the end */
static int swr_pos(int g)
{
    static const int gs[10]  = { 0, 204, 341, 438, 511, 613, 682, 837, 925, 1023 };
    static const int pos[10] = { 0, 200, 333, 433, 500, 658, 805, 948, 1000, 1000 };
    int i;

    if (g < 0)
        return -1;
    for (i = 0; i < 8 && g > gs[i + 1]; i++)
        ;
    if (g >= 1023)
        return 1000;
    return pos[i] + (pos[i + 1] - pos[i]) * (g - gs[i]) / (gs[i + 1] - gs[i]);
}

/* a quantity's position on the lower scale @k */
static int lower_pos(int k, const struct ui_meter *m)
{
    switch (k) {
    case UI_METER_PO:   return m->po_mw < 0 ? -1 : clamp(m->po_mw / 10);       /* 10 W */
    case UI_METER_SWR:  return swr_pos(m->swr_g);
    case UI_METER_ALC:  return m->alc < 0 ? -1 : clamp(m->alc * 10);
    case UI_METER_COMP: return m->comp_db < 0 ? -1 : clamp(m->comp_db * 50);    /* 20 dB */
    case UI_METER_VD:   return m->vd_mv < 0 ? -1 : clamp((m->vd_mv - 5000) / 10); /* 5..15 V */
    case UI_METER_ID:   return m->id_ma < 0 ? -1 : clamp(m->id_ma / 4);          /* 4 A */
    default:            return -1;
    }
}

static int bx0 = BX0;                   /* the meter being drawn's */

static int bar_x(const lv_area_t *a, int p)
{
    return a->x1 + bx0 + (BX1(a) - bx0) * p / 1000;
}

/* a scale's figures, its row's top at @fy, and its tag before them unless
 * !@tag */
static void figures(lv_layer_t *layer, const lv_area_t *a, int fy, const struct scale *s, bool tag)
{
    lv_draw_label_dsc_t label;
    lv_area_t box;

    lv_draw_label_dsc_init(&label);
    label.font = &ui_font_semi_10;

    /* the tag, amber as stock, then the figures centred on their marks
     * (the last kept inside the meter) */
    label.color = ui_c(UI_AMBER);
    label.text = s->tag;
    box = (lv_area_t){ a->x1, fy, a->x1 + BX0 + 8, fy + ROW_H };
    if (tag)
        lv_draw_label(layer, &label, &box);
    label.align = LV_TEXT_ALIGN_CENTER;
    for (int i = 0; i < s->n; i++) {
        int x = bar_x(a, s->marks[i].pos);

        if (!s->marks[i].text[0] || (i == 0 && tag && s->tag[2]))
            continue;                   /* a three-letter tag covers the first figure */
        label.text = s->marks[i].text;
        label.color = ui_c(s->marks[i].text[0] == '+' ? UI_RED : UI_FG);
        box = (lv_area_t){ x - 16, fy, x + 16, fy + ROW_H };
        if (s->marks[i].pos == 1000) {  /* the scale's end: its figure ends at the meter's edge */
            box = (lv_area_t){ x - 40, fy, a->x2, fy + ROW_H };
            label.align = LV_TEXT_ALIGN_RIGHT;
        }
        lv_draw_label(layer, &label, &box);
        label.align = LV_TEXT_ALIGN_CENTER;
    }
}

/* a scale's rule at row @y and its ticks up from it: 2 px at the marks,
 * 1 px half way between them (S2, S4 ..., +10, +30, +50 on the
 * signal's); dim grey, dim red from the scale's red mark on unless @mono
 * (the rule under the bar, as stock's) */
static void rule(lv_layer_t *layer, const lv_area_t *a, int y, bool mono, const struct scale *s)
{
    lv_draw_rect_dsc_t r;
    lv_area_t box;
    int x0 = bar_x(a, 0), x1 = bar_x(a, 1000);
    int red_x = s->red <= 1000 && !mono ? bar_x(a, s->red) : x1 + 1;

    lv_draw_rect_dsc_init(&r);
    r.bg_color = ui_c(LINE);
    box = (lv_area_t){ x0, y, (red_x <= x1 ? red_x : x1 + 1) - 1, y };
    lv_draw_rect(layer, &r, &box);
    if (red_x <= x1) {
        r.bg_color = ui_c(LINE_R);
        box = (lv_area_t){ red_x, y, x1, y };
        lv_draw_rect(layer, &r, &box);
    }
    for (int i = 0; i < s->n; i++) {
        for (int half = 0; half < 2; half++) {
            int p = s->marks[i].pos, x, len = half ? 1 : 2;

            if (half) {
                if (i + 1 == s->n)
                    break;
                p = (p + s->marks[i + 1].pos) / 2;
            }
            x = bar_x(a, p);
            if (x > x1)
                x = x1;
            r.bg_color = ui_c(x >= red_x ? LINE_R : LINE);
            box = (lv_area_t){ x, y - len, x, y - 1 };
            lv_draw_rect(layer, &r, &box);
        }
    }
}

/* the bar at row @y: a comb of segments, lit to @pos in @s's colour (red
 * past its red mark), the rest dark */
static void bar(lv_layer_t *layer, const lv_area_t *a, int y, const struct scale *s, int pos)
{
    lv_draw_rect_dsc_t r;
    lv_area_t box;
    int x0 = bar_x(a, 0), x1 = bar_x(a, 1000);
    int lit = pos >= 0 ? bar_x(a, pos) : x0 - 1;
    int red_x = s->red <= 1000 ? bar_x(a, s->red) : x1 + 1;

    lv_draw_rect_dsc_init(&r);
    for (int x = x0; x + SEG_W - 1 <= x1; x += SEG_P) {
        r.bg_color = ui_c(x > lit ? DARK : x >= red_x ? UI_RED : s->colour);
        box = (lv_area_t){ x, y, x + SEG_W - 1, y + BAR_H - 1 };
        lv_draw_rect(layer, &r, &box);
    }
}

/* As stock's: the S scale over the bar, the scale a touch picks (Po, SWR
 * ...) under it; the bar reads the signal while receiving, the lower
 * scale's quantity while transmitting */
static void draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    struct meter *m = lv_obj_get_user_data(o);
    lv_layer_t *layer = lv_event_get_layer(e);
    const struct scale *low;
    lv_area_t a;
    int y;

    lv_obj_get_coords(o, &a);
    y = a.y1;
    m->lower = last_lower;              /* as the other meter's touch left it */
    low = &lower[m->lower];
    if (m->compact) {
        /* as stock's: "S/SWR" (the lower scale's tag) before a bar
         * between two rules, the S scale over it, the lower one's while
         * transmitting */
        const struct scale *s = m->tx ? low : &s_small;
        lv_draw_label_dsc_t label;
        lv_area_t box = { a.x1, y + BAR_Y - 4, a.x1 + BX0_C, y + BAR_Y - 4 + ROW_H };
        char tag[8];

        lv_snprintf(tag, sizeof tag, "S/%s", low->tag);
        lv_draw_label_dsc_init(&label);
        label.font = &ui_font_semi_10;
        label.color = ui_c(UI_AMBER);
        label.text = tag;
        lv_draw_label(layer, &label, &box);
        bx0 = BX0_C;
        figures(layer, &a, y + FIG_UP, s, false);
        rule(layer, &a, y + RULE_UP, false, s);
        bar(layer, &a, y + BAR_Y, s, m->tx ? m->low : m->up);
        rule(layer, &a, y + RULE_LOW, true, s);
        bx0 = BX0;
        return;
    }
    figures(layer, &a, y + FIG_UP, &s_scale, true);
    rule(layer, &a, y + RULE_UP, false, &s_scale);
    if (m->tx)
        bar(layer, &a, y + BAR_Y, low, m->low);
    else
        bar(layer, &a, y + BAR_Y, &s_scale, m->up);
    rule(layer, &a, y + RULE_LOW, true, low);
    figures(layer, &a, y + FIG_LOW, low, true);
}

/* a touch: the next lower scale: Po, SWR, ALC, COMP, VD, ID (its bar from the next set) */
static void on_click(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    struct meter *m = lv_obj_get_user_data(o);

    m->lower = last_lower = (m->lower + 1) % UI_METER_LOWER_COUNT;
    m->low = -1;
    lv_obj_invalidate(o);
}

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

lv_obj_t *ui_meter_create(lv_obj_t *parent, int x, int y)
{
    lv_obj_t *o = ui_box(parent, x, y, W, H);
    struct meter *m = lv_malloc_zeroed(sizeof *m);

    m->lower = last_lower;
    m->up = m->low = -1;
    lv_obj_set_user_data(o, m);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(o, 4);
    lv_obj_add_event_cb(o, draw, LV_EVENT_DRAW_MAIN, 0);
    lv_obj_add_event_cb(o, on_click, LV_EVENT_CLICKED, 0);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, m);
    return o;
}

void ui_meter_set(lv_obj_t *o, const struct ui_meter *v)
{
    struct meter *m = lv_obj_get_user_data(o);
    int up, low;

    m->lower = last_lower;              /* as the other meter's touch left it */
    up = v->tx ? lower_pos(UI_METER_PO, v) : s_pos(v->s_db);
    low = lower_pos(m->lower, v);

    if (up == m->up && low == m->low && v->tx == m->tx)
        return;
    m->up = up, m->low = low, m->tx = v->tx;
    lv_obj_invalidate(o);
}

enum ui_meter_lower ui_meter_lower(lv_obj_t *o)
{
    return ((struct meter *)lv_obj_get_user_data(o))->lower;
}

void ui_meter_set_compact(lv_obj_t *o)
{
    struct meter *m = lv_obj_get_user_data(o);

    m->compact = true;
    lv_obj_set_height(o, RULE_LOW + 1);
    lv_obj_invalidate(o);
}
