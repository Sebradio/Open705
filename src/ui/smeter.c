/* The analog S-meter, drawn in its LV_EVENT_DRAW_MAIN handler.
 *
 * Geometry (pixels, in the object): the pivot at PX, PY, the arc's radius
 * R, from A0 to A1 degrees (LVGL: 0 = right, clockwise, so 205..335 is the
 * upper part of the circle, tilted right). A reading becomes a position
 * 0..1000 along the arc: S1..S9 take 0..550, S9..+20 550..750, +20..+40
 * 750..900, +40..+60 900..1000. */
#include "smeter.h"
#include "theme.h"

#define PX 62
#define PY 70
#define R  46
#define A0 205
#define A1 335
#define SEGS 26                         /* the arc in short pieces, each its own colour */
#define ARC_W 4

struct meter {
    lv_obj_t *readout;
    int db;
    int pos;                            /* 0..1000, -1 none */
};

static int position(int db)
{
    if (db == UI_SMETER_NONE)
        return -1;
    if (db <= -48) return 0;
    if (db <= 0)   return (db + 48) * 550 / 48;
    if (db <= 20)  return 550 + db * 10;
    if (db <= 40)  return 750 + (db - 20) * 150 / 20;
    if (db <= 60)  return 900 + (db - 40) * 100 / 20;
    return 1000;
}

/* the point at @r along the angle for position @p, in screen pixels */
static lv_point_t at(const lv_area_t *a, int p, int r)
{
    int ang = A0 + (A1 - A0) * p / 1000;
    lv_point_t pt;

    pt.x = a->x1 + PX + r * lv_trigo_cos(ang) / LV_TRIGO_SIN_MAX;
    pt.y = a->y1 + PY + r * lv_trigo_sin(ang) / LV_TRIGO_SIN_MAX;
    return pt;
}

/* colour of the arc at position @p: cyan fading to green up to S9, then
 * amber to +10 dB, red above */
static lv_color_t arc_colour(int p)
{
    if (p < 550)
        return lv_color_mix(ui_c(UI_GREEN), ui_c(UI_CYAN), p * 255 / 550);
    if (p < 600)
        return ui_c(UI_AMBER);
    return ui_c(UI_RED);
}

static void draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    struct meter *m = lv_obj_get_user_data(o);
    lv_layer_t *layer = lv_event_get_layer(e);
    static const struct { const char *t; int p; } marks[] = {
        { "1", 0 }, { "", 138 }, { "5", 275 }, { "", 412 }, { "9", 550 },
        { "+20", 750 }, { "", 900 }, { "+60", 1000 },
    };                                  /* "": a tick only (12 px figures need the room) */
    lv_area_t a;
    lv_draw_arc_dsc_t arc;
    lv_draw_line_dsc_t line;
    lv_draw_label_dsc_t label;

    lv_obj_get_coords(o, &a);

    /* the arc: lit pieces get a faint wide copy under them, a glow */
    lv_draw_arc_dsc_init(&arc);
    arc.center.x = a.x1 + PX;
    arc.center.y = a.y1 + PY;
    arc.radius = R;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < SEGS; i++) {
            int p0 = i * 1000 / SEGS, p1 = (i + 1) * 1000 / SEGS;
            int lit = m->pos >= 0 && p0 <= m->pos;

            if (pass == 0 && !lit)
                continue;
            arc.start_angle = A0 + (A1 - A0) * p0 / 1000;
            arc.end_angle = A0 + (A1 - A0) * p1 / 1000 + 1;     /* no gaps */
            arc.width = pass == 0 ? ARC_W + 4 : ARC_W;
            arc.radius = pass == 0 ? R + 2 : R;
            arc.color = lit ? arc_colour(p0) : ui_c(0x283240);
            arc.opa = pass == 0 ? LV_OPA_20 : LV_OPA_COVER;
            lv_draw_arc(layer, &arc);
        }
    }

    /* ticks inside the arc, figures outside */
    lv_draw_line_dsc_init(&line);
    line.color = ui_c(UI_FG);
    line.width = 1;
    lv_draw_label_dsc_init(&label);
    label.font = &ui_font_semi_12;
    label.align = LV_TEXT_ALIGN_CENTER;
    for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; i++) {
        lv_point_t p1 = at(&a, marks[i].p, R - 4), p2 = at(&a, marks[i].p, R - 9);
        lv_point_t c = at(&a, marks[i].p, R + 11);
        lv_area_t box = { c.x - 15, c.y - 7, c.x + 15, c.y + 7 };

        line.p1.x = p1.x, line.p1.y = p1.y, line.p2.x = p2.x, line.p2.y = p2.y;
        lv_draw_line(layer, &line);
        if (!marks[i].t[0])
            continue;
        label.text = marks[i].t;
        label.color = ui_c(marks[i].t[0] == '+' ? UI_RED : UI_FG);
        lv_draw_label(layer, &label, &box);
    }

    /* the needle: a wide faint line under a thin bright one */
    if (m->pos >= 0) {
        lv_point_t base = at(&a, m->pos, 6), tip = at(&a, m->pos, R + 2);

        line.p1.x = base.x, line.p1.y = base.y, line.p2.x = tip.x, line.p2.y = tip.y;
        line.round_start = line.round_end = 1;
        line.color = ui_c(0xFFECC8);
        line.width = 5;
        line.opa = LV_OPA_20;
        lv_draw_line(layer, &line);
        line.width = 2;
        line.opa = LV_OPA_COVER;
        lv_draw_line(layer, &line);
    }

    /* the pivot */
    {
        lv_draw_rect_dsc_t r;
        lv_area_t c = { a.x1 + PX - 4, a.y1 + PY - 4, a.x1 + PX + 4, a.y1 + PY + 4 };

        lv_draw_rect_dsc_init(&r);
        r.radius = LV_RADIUS_CIRCLE;
        r.bg_color = ui_c(0x323C4C);
        r.border_color = ui_c(UI_EDGE);
        r.border_width = 1;
        lv_draw_rect(layer, &r, &c);
    }
}

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

lv_obj_t *ui_smeter_create(lv_obj_t *parent, int x, int y)
{
    lv_obj_t *o = ui_box(parent, x, y, UI_SMETER_WIDTH, UI_SMETER_HEIGHT);
    struct meter *m = lv_malloc_zeroed(sizeof *m);

    m->db = UI_SMETER_NONE + 1;         /* differs from anything: the first set draws */
    m->pos = -1;
    lv_obj_set_user_data(o, m);
    lv_obj_add_event_cb(o, draw, LV_EVENT_DRAW_MAIN, 0);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, m);
    m->readout = ui_text(o, &ui_font_bold_16, UI_FG, "S--");
    lv_obj_align(m->readout, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *db = ui_text(o, &ui_font_semi_12, UI_DIM, "dB");
    lv_obj_align(db, LV_ALIGN_BOTTOM_RIGHT, -2, -1);
    ui_smeter_set(o, UI_SMETER_NONE);
    return o;
}

void ui_smeter_set(lv_obj_t *o, int db)
{
    struct meter *m = lv_obj_get_user_data(o);
    int pos = position(db);

    if (db == m->db)
        return;
    m->db = db;
    if (db == UI_SMETER_NONE)
        lv_label_set_text(m->readout, "S--");
    else if (db <= 0)
        lv_label_set_text_fmt(m->readout, "S%d", db <= -48 ? 1 : 9 + db / 6);
    else
        lv_label_set_text_fmt(m->readout, "S9+%d", (db + 5) / 10 * 10);
    if (pos != m->pos) {
        m->pos = pos;
        lv_obj_invalidate(o);
    }
}
