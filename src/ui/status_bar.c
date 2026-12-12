/* The status bar: a row of chips on the left, GPS, supply voltage and the
 * clock (UTC, no label: as on the stock screen) on the right. The chips are laid out again (left to right,
 * each as wide as its text) whenever a tag's text changes. */
#include "chip.h"
#include "status_bar.h"
#include "theme.h"

#define GAP 3

struct bar {
    lv_obj_t *vfo, *tag[UI_TAG_COUNT];
    lv_obj_t *gps_dot, *gps, *volts, *clock;
    struct ui_status shown;
    bool first;
};

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

lv_obj_t *ui_status_bar_create(lv_obj_t *parent)
{
    lv_obj_t *o = ui_box(parent, 0, 0, LV_HOR_RES, UI_STATUS_HEIGHT);
    struct bar *b = lv_malloc_zeroed(sizeof *b);

    lv_obj_set_user_data(o, b);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, b);
    b->vfo = ui_chip_create(o, &ui_font_semi_12, 4, 2, 0, 18, "VFO A");
    ui_chip_set_look(b->vfo, UI_CHIP_CYAN);
    for (int i = 0; i < UI_TAG_COUNT; i++)
        b->tag[i] = ui_chip_create(o, &ui_font_semi_12, 0, 2, 0, 18, "");
    b->clock = ui_text(o, &ui_font_semi_14, UI_FG, "--:--");
    lv_obj_align(b->clock, LV_ALIGN_TOP_RIGHT, -4, 2);
    b->volts = ui_text(o, &ui_font_semi_14, UI_GREEN, "--.-V");
    lv_obj_align(b->volts, LV_ALIGN_TOP_RIGHT, -52, 2);
    b->gps = ui_text(o, &ui_font_semi_12, UI_DIM, "GPS");
    lv_obj_align(b->gps, LV_ALIGN_TOP_RIGHT, -100, 4);
    b->gps_dot = ui_box(o, 0, 0, 7, 7);
    lv_obj_set_style_radius(b->gps_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b->gps_dot, LV_OPA_COVER, 0);
    lv_obj_align(b->gps_dot, LV_ALIGN_TOP_RIGHT, -131, 8);
    b->first = true;
    return o;
}

/* the chips left to right, each after the last */
static void layout(struct bar *b)
{
    int x;

    lv_obj_update_layout(b->vfo);
    x = 4 + lv_obj_get_width(b->vfo) + GAP;
    for (int i = 0; i < UI_TAG_COUNT; i++) {
        lv_obj_update_layout(b->tag[i]);
        lv_obj_set_x(b->tag[i], x);
        x += lv_obj_get_width(b->tag[i]) + GAP;
    }
}

void ui_status_bar_set(lv_obj_t *o, const struct ui_status *s)
{
    struct bar *b = lv_obj_get_user_data(o);
    struct ui_status *was = &b->shown;
    bool relayout = b->first;
    char text[16];

    if (b->first || s->vfo != was->vfo || s->memory != was->memory) {
        if (s->vfo)
            lv_snprintf(text, sizeof text, "VFO %c", s->vfo);
        else
            lv_snprintf(text, sizeof text, "MEM %u", s->memory);
        ui_chip_set_text(b->vfo, text);
        relayout = true;
    }
    for (int i = 0; i < UI_TAG_COUNT; i++) {
        const char *t = s->tag[i] ? s->tag[i] : "";

        if (b->first || lv_strcmp(lv_label_get_text(b->tag[i]), t)) {
            lv_label_set_text(b->tag[i], t);
            relayout = true;
        }
        if (b->first || s->on[i] != was->on[i])
            ui_chip_set_look(b->tag[i], s->on[i] ? UI_CHIP_ON : UI_CHIP_OFF);
    }
    if (relayout)
        layout(b);
    if (b->first || s->volts_x10 != was->volts_x10) {
        if (s->volts_x10 < 0)
            lv_label_set_text(b->volts, "--.-V");
        else
            lv_label_set_text_fmt(b->volts, "%d.%dV", s->volts_x10 / 10, s->volts_x10 % 10);
    }
    if (b->first || s->minutes != was->minutes) {
        if (s->minutes < 0)
            lv_label_set_text(b->clock, "--:--");
        else
            lv_label_set_text_fmt(b->clock, "%02d:%02d", s->minutes / 60 % 24, s->minutes % 60);
    }
    if (b->first || s->gps != was->gps) {
        lv_obj_set_style_bg_color(b->gps_dot, ui_c(s->gps ? UI_GREEN : UI_FAINT), 0);
        lv_obj_set_style_text_color(b->gps, ui_c(s->gps ? UI_DIM : UI_FAINT), 0);
    }
    *was = *s;
    b->first = false;
}
