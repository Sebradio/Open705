/* The transmit warning: see warn.h. On the top layer, over everything
 * but the popups' cards, built on the first use and then only shown or
 * hidden. */
#include "warn.h"
#include "theme.h"

#define EDGE  0xF0A830                  /* amber */
#define FILL  0x2A200C
#define BX    105                       /* the bubble: in the scope, under its header */
#define BY    160
#define BW    270
#define BH    44

static lv_obj_t *bubble, *first_l, *second_l, *tag, *tag_l;

/* the warning triangle at the bubble's left, a "!" in it */
static void draw_triangle(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t r;
    lv_area_t a, bar;
    int x, y;

    lv_obj_get_coords(o, &a);
    x = a.x1 + 14;
    y = a.y1 + 12;
    lv_draw_rect_dsc_init(&r);          /* a row at a time (lv_draw_triangle drew small ones as a dot) */
    r.bg_color = ui_c(EDGE);
    for (int i = 0; i < 18; i++) {
        int half = 1 + i * 10 / 17;

        bar.x1 = x + 10 - half, bar.x2 = x + 10 + half, bar.y1 = bar.y2 = y + i;
        lv_draw_rect(layer, &r, &bar);
    }
    r.bg_color = ui_c(FILL);            /* the "!": a bar and a dot */
    bar.x1 = x + 9, bar.x2 = x + 11, bar.y1 = y + 6, bar.y2 = y + 12;
    lv_draw_rect(layer, &r, &bar);
    bar.y1 = y + 14, bar.y2 = y + 15;
    lv_draw_rect(layer, &r, &bar);
}

static void build(void)
{
    bubble = ui_box(lv_layer_top(), BX, BY, BW, BH);
    lv_obj_set_style_radius(bubble, 10, 0);
    lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bubble, ui_c(FILL), 0);
    lv_obj_set_style_border_width(bubble, 2, 0);
    lv_obj_set_style_border_color(bubble, ui_c(EDGE), 0);
    lv_obj_add_event_cb(bubble, draw_triangle, LV_EVENT_DRAW_MAIN_END, 0);
    first_l = ui_text(bubble, &ui_font_bold_16, UI_FG, "");
    lv_obj_set_pos(first_l, 42, 3);
    second_l = ui_text(bubble, &ui_font_semi_12, 0xF0C880, "");
    lv_obj_set_pos(second_l, 42, 24);

    tag = ui_box(lv_layer_top(), 334, 26, LV_SIZE_CONTENT, 20);   /* as wide as "SWR 3.2" */
    lv_obj_set_style_pad_hor(tag, 6, 0);
    lv_obj_set_style_radius(tag, 4, 0);
    lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tag, ui_c(EDGE), 0);
    tag_l = ui_text(tag, &ui_font_semi_14, 0x1A1204, "");
    lv_obj_center(tag_l);
}

static void set(lv_obj_t *l, const char *t)
{
    if (lv_strcmp(lv_label_get_text(l), t))
        lv_label_set_text(l, t);
}

void ui_warn_show(const char *first, const char *second, const char *t)
{
    if (!bubble)
        build();
    set(first_l, first);
    set(second_l, second ? second : "");
    /* one line alone: in the middle */
    lv_obj_set_y(first_l, second && second[0] ? 3 : 11);
    lv_obj_remove_flag(bubble, LV_OBJ_FLAG_HIDDEN);
    if (t && t[0]) {
        set(tag_l, t);
        lv_obj_center(tag_l);
        lv_obj_set_pos(tag, 334, 26);   /* over AGC's tag: no AGC while transmitting */
        lv_obj_remove_flag(tag, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(tag, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_warn_hide(void)
{
    if (!bubble)
        return;
    lv_obj_add_flag(bubble, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(tag, LV_OBJ_FLAG_HIDDEN);
}
