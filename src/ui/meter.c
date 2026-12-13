/* The bar meter, drawn in its LV_EVENT_DRAW_MAIN handler.
 *
 * Each scale is a tag ("S", "Po"), figures at their marks, and a bar
 * BAR_H high under them from BX0 to the right edge less a margin. A
 * reading becomes a position 0..1000 along the bar; the bar is lit up to
 * it, in the scale's colour, red from the scale's red mark on. */
#include "meter.h"
#include "theme.h"

#define W      UI_METER_WIDTH
#define H      UI_METER_HEIGHT
#define BX0    24                       /* the bars' left end (the tag before it) */
#define BX1(a) (lv_area_get_width(a) - 6)  /* ... and right end (the width is the layout's) */
#define ROW_H  14                       /* a row of figures */
#define BAR_H  4
#define Y_UP   0                        /* the upper scale's figures, its bar under them */
#define Y_LOW  21                       /* the lower one's */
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
    "S", { { "1", 0 }, { "3", 138 }, { "5", 275 }, { "7", 412 }, { "9", 550 },
           { "+20", 750 }, { "", 900 }, { "+60", 1000 } }, 8, UI_GREEN, 551,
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

static int last_lower = UI_METER_ID;    /* the lower scale, kept across rebuilds of the screen */

struct meter {
    int lower;                          /* the lower scale's quantity */
    bool tx;
    int up, low;                        /* the bars, 0..1000, -1 dark */
};

static int clamp(int p)
{
    return p < 0 ? 0 : p > 1000 ? 1000 : p;
}

/* the signal: S1..S9 over 0..550, then +20 at 750, +40 900, +60 1000 */
static int s_pos(int db)
{
    if (db == UI_METER_S_NONE)
        return -1;
    if (db <= -48) return 0;
    if (db <= 0)   return (db + 48) * 550 / 48;
    if (db <= 20)  return 550 + db * 10;
    if (db <= 40)  return 750 + (db - 20) * 150 / 20;
    return clamp(900 + (db - 40) * 100 / 20);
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

static int bar_x(const lv_area_t *a, int p)
{
    return a->x1 + BX0 + (BX1(a) - BX0) * p / 1000;
}

static void draw_scale(lv_layer_t *layer, const lv_area_t *a, int y, const struct scale *s, int pos)
{
    lv_draw_label_dsc_t label;
    lv_draw_rect_dsc_t r;
    lv_area_t box;
    int by = a->y1 + y + ROW_H + 1;

    lv_draw_label_dsc_init(&label);
    label.font = &ui_font_semi_12;

    /* the tag, amber as stock, then the figures centred on their marks
     * (the last kept inside the meter) */
    label.color = ui_c(UI_AMBER);
    label.text = s->tag;
    box = (lv_area_t){ a->x1, a->y1 + y, a->x1 + BX0 + 8, a->y1 + y + ROW_H };
    lv_draw_label(layer, &label, &box);
    label.align = LV_TEXT_ALIGN_CENTER;
    for (int i = 0; i < s->n; i++) {
        int x = bar_x(a, s->marks[i].pos);

        if (!s->marks[i].text[0] || (i == 0 && s->tag[2]))
            continue;                   /* a three-letter tag covers the first figure */
        label.text = s->marks[i].text;
        label.color = ui_c(s->marks[i].text[0] == '+' ? UI_RED : UI_FG);
        box = (lv_area_t){ x - 16, a->y1 + y, x + 16, a->y1 + y + ROW_H };
        if (s->marks[i].pos == 1000) {  /* the scale's end: its figure ends at the meter's edge */
            box = (lv_area_t){ x - 40, a->y1 + y, a->x2, a->y1 + y + ROW_H };
            label.align = LV_TEXT_ALIGN_RIGHT;
        }
        lv_draw_label(layer, &label, &box);
        label.align = LV_TEXT_ALIGN_CENTER;
    }

    /* the bar: dark, lit to the reading */
    lv_draw_rect_dsc_init(&r);
    r.radius = 1;
    r.bg_color = ui_c(DARK);
    box = (lv_area_t){ bar_x(a, 0), by, bar_x(a, 1000), by + BAR_H - 1 };
    lv_draw_rect(layer, &r, &box);
    if (pos >= 0) {
        int red = s->red <= 1000 && pos > s->red;

        r.bg_color = ui_c(s->colour);
        box.x2 = bar_x(a, red ? s->red : pos);
        lv_draw_rect(layer, &r, &box);
        if (red) {
            r.bg_color = ui_c(UI_RED);
            box.x1 = box.x2;
            box.x2 = bar_x(a, pos);
            lv_draw_rect(layer, &r, &box);
        }
    }
}

static void draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    struct meter *m = lv_obj_get_user_data(o);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;

    lv_obj_get_coords(o, &a);
    draw_scale(layer, &a, Y_UP, m->tx ? &lower[UI_METER_PO] : &s_scale, m->up);
    draw_scale(layer, &a, Y_LOW, &lower[m->lower], m->low);
}

/* a touch: the next quantity on the lower scale (its bar from the next set) */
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
    int up = v->tx ? lower_pos(UI_METER_PO, v) : s_pos(v->s_db);
    int low = lower_pos(m->lower, v);

    if (up == m->up && low == m->low && v->tx == m->tx)
        return;
    m->up = up, m->low = low, m->tx = v->tx;
    lv_obj_invalidate(o);
}

enum ui_meter_lower ui_meter_lower(lv_obj_t *o)
{
    return ((struct meter *)lv_obj_get_user_data(o))->lower;
}
