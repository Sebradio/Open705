/* The frequency display: three labels on one baseline (dim leading zeros,
 * the rest of MHz and kHz, the Hz part to 10 Hz as on the stock screen)
 * and the step mark, a small triangle over the digit the step moves.
 *
 * The digit fonts are tabular (tools/mkfont.py --tabular): every digit has
 * the same advance, so the x of each digit is fixed and the labels never
 * have to be measured again once placed. */
#include "freq.h"
#include "theme.h"

#define BIG   (&ui_font_freq_60)
#define SMALL (&ui_font_freq_36)

struct freq {
    lv_obj_t *zeros, *main, *hz, *bar;
    uint32_t hz_shown, step;
    int digit_w, dot_w, small_digit_w, small_dot_w;
    int top, small_top;                 /* the digits' tops, the step mark over them */
};

static int ascent(const lv_font_t *f)
{
    return lv_font_get_line_height(f) - f->base_line;
}

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

#define MARK_W UI_FREQ_MARK_W           /* the step mark, pointing down */
#define MARK_H UI_FREQ_MARK_H
#define MARK_GAP UI_FREQ_MARK_GAP
#define HEAD (MARK_H + MARK_GAP)        /* room over the digits for the mark */

/* the step mark over the digit the step moves (its highest: 8.33 kHz the
 * 1 kHz digit, 12.5 kHz the 10 kHz one): digits are, from the left, MHz x3
 * '.' kHz x3 '.' Hz x2 (100 and 10 Hz, in the small font); a step under
 * 10 Hz has no digit and no mark */
static void place_bar(struct freq *f)
{
    static const uint32_t steps[] = { 1000000, 100000, 10000, 1000, 100, 10 };
    unsigned hz = f->hz_shown == 0xFFFFFFFF ? 0 : f->hz_shown;
    unsigned digit[6] = { hz / 1000000 % 10, hz / 100000 % 10, hz / 10000 % 10, hz / 1000 % 10,
                          hz / 100 % 10, hz / 10 % 10 };
    int x, k = -1;

    for (int i = 5; i >= 0; i--)
        if (f->step >= steps[i])
            k = i;
    if (k < 0 || f->step > 9999999) {
        lv_obj_add_flag(f->bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (k == 0)                         /* 1 MHz: the last MHz digit */
        x = 2 * f->digit_w;
    else if (k <= 3)                    /* 100 kHz .. 1 kHz */
        x = 3 * f->digit_w + f->dot_w + (k - 1) * f->digit_w;
    else                                /* 100, 10 Hz */
        x = 6 * f->digit_w + f->dot_w + f->small_dot_w + (k - 4) * f->small_digit_w;
    /* over the middle of the digit as drawn ("1" and "4" are not in the
     * middle of their cells), MARK_GAP above its top (the small digits'
     * top for the Hz ones) */
    x += ui_freq_digit_middle(k <= 3 ? BIG : SMALL, '0' + digit[k]);
    lv_obj_set_pos(f->bar, x - MARK_W / 2, (k <= 3 ? f->top : f->small_top) - MARK_H - MARK_GAP);
    lv_obj_remove_flag(f->bar, LV_OBJ_FLAG_HIDDEN);
}

static void draw_mark(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_draw_rect_dsc_t d;
    lv_area_t a, r;

    /* a row of pixels at a time, each 2 shorter (lv_draw_triangle drew
     * a triangle this small as a dot) */
    lv_obj_get_coords(o, &a);
    lv_draw_rect_dsc_init(&d);
    d.bg_color = ui_c(UI_FG);           /* the digits' colour */
    for (int y = 0; y < MARK_H; y++) {
        r.x1 = a.x1 + y;
        r.x2 = a.x1 + MARK_W - 1 - y;
        r.y1 = r.y2 = a.y1 + y;
        lv_draw_rect(lv_event_get_layer(e), &d, &r);
    }
}

lv_obj_t *ui_freq_mark_create(lv_obj_t *parent)
{
    lv_obj_t *m = ui_box(parent, 0, 0, MARK_W, MARK_H);

    lv_obj_add_event_cb(m, draw_mark, LV_EVENT_DRAW_MAIN_END, 0);
    return m;
}

int ui_freq_digit_middle(const lv_font_t *font, char c)
{
    lv_font_glyph_dsc_t g;

    if (!lv_font_get_glyph_dsc(font, &g, (uint32_t)c, 0))
        return lv_font_get_glyph_width(font, '0', 0) / 2;
    return g.ofs_x + g.box_w / 2;
}

int ui_freq_digit_top(const lv_font_t *font)
{
    lv_font_glyph_dsc_t g;

    if (!lv_font_get_glyph_dsc(font, &g, '0', 0))
        return 0;
    return ascent(font) - (g.box_h + g.ofs_y);
}

lv_obj_t *ui_freq_create(lv_obj_t *parent, int x, int y)
{
    struct freq *f = lv_malloc_zeroed(sizeof *f);
    lv_obj_t *o;
    int w;

    f->digit_w = lv_font_get_glyph_width(BIG, '0', 0);
    f->dot_w = lv_font_get_glyph_width(BIG, '.', 0);
    f->small_digit_w = lv_font_get_glyph_width(SMALL, '0', 0);
    f->small_dot_w = lv_font_get_glyph_width(SMALL, '.', 0);
    w = 6 * f->digit_w + f->dot_w + f->small_dot_w + 2 * f->small_digit_w;
    o = ui_box(parent, x, y, w, HEAD + ascent(BIG) + 8);
    lv_obj_set_user_data(o, f);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, f);

    f->zeros = ui_text(o, BIG, 0x343E4E, "");
    f->main = ui_text(o, BIG, UI_FG, "");
    f->hz = ui_text(o, SMALL, UI_FG, "");    /* the colour of the big digits */
    lv_obj_set_pos(f->zeros, 0, HEAD);
    lv_obj_set_y(f->main, HEAD);
    /* the small digits on the big ones' baseline */
    lv_obj_set_pos(f->hz, 6 * f->digit_w + f->dot_w, HEAD + ascent(BIG) - ascent(SMALL));
    f->top = HEAD + ui_freq_digit_top(BIG);
    f->small_top = HEAD + ascent(BIG) - ascent(SMALL) + ui_freq_digit_top(SMALL);
    f->bar = ui_freq_mark_create(o);
    f->hz_shown = 0xFFFFFFFF;
    ui_freq_set(o, 0);
    f->step = 1;                        /* not 0, so the next line hides the mark */
    ui_freq_set_step(o, 0);
    return o;
}

void ui_freq_set(lv_obj_t *o, uint32_t hz)
{
    struct freq *f = lv_obj_get_user_data(o);
    unsigned mhz = hz / 1000000 % 1000, khz = hz / 1000 % 1000, rest = hz % 1000;
    int zeros = mhz >= 100 ? 0 : mhz >= 10 ? 1 : 2;
    char text[16];

    if (hz == f->hz_shown)
        return;
    f->hz_shown = hz;
    lv_label_set_text(f->zeros, zeros == 2 ? "00" : zeros == 1 ? "0" : "");
    lv_snprintf(text, sizeof text, "%u.%03u", mhz, khz);
    lv_label_set_text(f->main, text);
    lv_obj_set_x(f->main, zeros * f->digit_w);
    lv_snprintf(text, sizeof text, ".%02u", rest / 10);
    lv_label_set_text(f->hz, text);
    place_bar(f);                       /* the mark over the new digit's middle */
}

void ui_freq_set_step(lv_obj_t *o, uint32_t step)
{
    struct freq *f = lv_obj_get_user_data(o);

    if (step == f->step)
        return;
    f->step = step;
    place_bar(f);
}

int ui_freq_mhz_width(lv_obj_t *o)
{
    struct freq *f = lv_obj_get_user_data(o);

    return 3 * f->digit_w;
}

int ui_freq_khz_end(lv_obj_t *o)
{
    struct freq *f = lv_obj_get_user_data(o);

    return 6 * f->digit_w + f->dot_w;
}
