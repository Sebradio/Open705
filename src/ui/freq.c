/* The frequency display: three labels on one baseline (dim leading zeros,
 * the rest of MHz and kHz, the Hz part to 10 Hz as on the stock screen)
 * and the step bar.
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
};

static int ascent(const lv_font_t *f)
{
    return lv_font_get_line_height(f) - f->base_line;
}

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

/* the step bar under the digit the step moves (its highest: 8.33 kHz the
 * 1 kHz digit, 12.5 kHz the 10 kHz one): digits are, from the left, MHz x3
 * '.' kHz x3 '.' Hz x2 (100 and 10 Hz, in the small font); a step under
 * 10 Hz has no digit and no bar */
static void place_bar(struct freq *f)
{
    static const uint32_t steps[] = { 1000000, 100000, 10000, 1000, 100, 10 };
    int x, w, k = -1;

    for (int i = 5; i >= 0; i--)
        if (f->step >= steps[i])
            k = i;
    if (k < 0 || f->step > 9999999) {
        lv_obj_add_flag(f->bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (k == 0) {                       /* 1 MHz: the last MHz digit */
        x = 2 * f->digit_w;
        w = f->digit_w;
    } else if (k <= 3) {                /* 100 kHz .. 1 kHz */
        x = 3 * f->digit_w + f->dot_w + (k - 1) * f->digit_w;
        w = f->digit_w;
    } else {                            /* 100, 10 Hz */
        x = 6 * f->digit_w + f->dot_w + f->small_dot_w + (k - 4) * f->small_digit_w;
        w = f->small_digit_w;
    }
    lv_obj_set_pos(f->bar, x + 2, ascent(BIG) + 4);
    lv_obj_set_width(f->bar, w - 4);
    lv_obj_remove_flag(f->bar, LV_OBJ_FLAG_HIDDEN);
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
    o = ui_box(parent, x, y, w, ascent(BIG) + 8);
    lv_obj_set_user_data(o, f);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, f);

    f->zeros = ui_text(o, BIG, 0x343E4E, "");
    f->main = ui_text(o, BIG, UI_FG, "");
    f->hz = ui_text(o, SMALL, UI_FG, "");    /* the colour of the big digits */
    lv_obj_set_pos(f->zeros, 0, 0);
    /* the small digits on the big ones' baseline */
    lv_obj_set_pos(f->hz, 6 * f->digit_w + f->dot_w, ascent(BIG) - ascent(SMALL));
    f->bar = ui_box(o, 0, 0, 10, 2);
    lv_obj_set_style_bg_opa(f->bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(f->bar, ui_c(UI_AMBER), 0);
    lv_obj_set_style_radius(f->bar, 1, 0);
    f->hz_shown = 0xFFFFFFFF;
    ui_freq_set(o, 0);
    f->step = 1;                        /* not 0, so the next line hides the bar */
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
