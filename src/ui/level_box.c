/* The box beside the AF/RF-SQL knob: see level_box.h. Built once, on first
 * use; cells not needed are hidden. Measured on the stock screen (E1.40 in
 * the emulator, AF GAIN and RF GAIN / SQL): a cell 118 x 58 at x 0, the
 * bottom one at y 214; title at +12/+1, the bar 70 x 13 at +25/+23 with a
 * 1 px light edge and black inside, the percentage centred below. */
#include "level_box.h"
#include "theme.h"

#define CELL_W      118
#define CELL_H      58
#define BAR_X       25
#define BAR_Y       23
#define BAR_W       70
#define BAR_H       13
#define TEXT_Y      38

#define EDGE        0x4A484A            /* the cells' edge, grey */
#define BAR_EDGE    0xC8C8C8
#define SEL_FILL    0x5AA1CD            /* selected: light blue */
#define SEL_TEXT    0x000000
#define SEL_BAR     0xF6C200            /* orange */
#define OFF_FILL    0x000000            /* not selected: black */
#define OFF_TEXT    0xFFFFFF
#define OFF_BAR     0x4ADEEE            /* cyan */

static struct {
    lv_obj_t *obj, *name, *bar, *percent;
} cells[UI_LEVEL_BOX_MAX];
static lv_timer_t *timer;
static ui_level_tap_cb tap_cb;
static int shown;                       /* cells in use, 0 when hidden */

static void on_timeout(lv_timer_t *t)
{
    ui_level_box_hide();
}

static void on_tap(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);

    if (tap_cb)
        tap_cb(i);
}

static void create(void)
{
    for (int i = 0; i < UI_LEVEL_BOX_MAX; i++) {
        lv_obj_t *c = lv_obj_create(lv_layer_top());

        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(c, CELL_W, CELL_H);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_set_style_radius(c, 0, 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_border_color(c, ui_c(EDGE), 0);
        lv_obj_add_event_cb(c, on_tap, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
        cells[i].obj = c;

        cells[i].name = ui_text(c, &ui_font_semi_14, OFF_TEXT, "");
        lv_obj_set_pos(cells[i].name, 12, 1);

        cells[i].bar = lv_bar_create(c);
        lv_obj_set_pos(cells[i].bar, BAR_X, BAR_Y);
        lv_obj_set_size(cells[i].bar, BAR_W, BAR_H);
        lv_bar_set_range(cells[i].bar, 0, 100);
        lv_obj_remove_flag(cells[i].bar, LV_OBJ_FLAG_CLICKABLE);    /* the cell takes the tap */
        lv_obj_set_style_radius(cells[i].bar, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(cells[i].bar, 0, LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(cells[i].bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(cells[i].bar, ui_c(0x000000), LV_PART_MAIN);
        lv_obj_set_style_border_width(cells[i].bar, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(cells[i].bar, ui_c(BAR_EDGE), LV_PART_MAIN);
        lv_obj_set_style_pad_all(cells[i].bar, 2, LV_PART_MAIN);   /* black between edge and fill */

        cells[i].percent = ui_text(c, &ui_font_semi_14, OFF_TEXT, "");
        lv_obj_set_width(cells[i].percent, CELL_W - 2);
        lv_obj_set_style_text_align(cells[i].percent, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(cells[i].percent, 0, TEXT_Y);
    }
    timer = lv_timer_create(on_timeout, 1000, 0);
    lv_timer_pause(timer);
}

void ui_level_box_show(const struct ui_level_item *items, int n, int selected,
                       uint32_t ms, ui_level_tap_cb tapped)
{
    if (!timer)
        create();
    if (n > UI_LEVEL_BOX_MAX)
        n = UI_LEVEL_BOX_MAX;
    tap_cb = tapped;
    for (int i = 0; i < UI_LEVEL_BOX_MAX; i++) {
        lv_obj_t *c = cells[i].obj;
        int sel = i == selected;
        int p = i < n ? items[i].percent : 0;

        if (i >= n) {
            lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        /* from the bottom up, each cell one line over the next one's edge */
        lv_obj_set_pos(c, 0, LV_VER_RES - CELL_H - (n - 1 - i) * (CELL_H - 1));
        lv_obj_set_style_bg_color(c, ui_c(sel ? SEL_FILL : OFF_FILL), 0);
        lv_label_set_text(cells[i].name, items[i].name);
        lv_obj_set_style_text_color(cells[i].name, ui_c(sel ? SEL_TEXT : OFF_TEXT), 0);
        p = p < 0 ? 0 : p > 100 ? 100 : p;
        lv_bar_set_value(cells[i].bar, p, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(cells[i].bar, ui_c(sel ? SEL_BAR : OFF_BAR), LV_PART_INDICATOR);
        lv_label_set_text_fmt(cells[i].percent, "%d%%", p);
        lv_obj_set_style_text_color(cells[i].percent, ui_c(sel ? SEL_TEXT : OFF_TEXT), 0);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(c);      /* over a popup opened since */
    }
    shown = n;
    lv_timer_set_period(timer, ms);
    lv_timer_reset(timer);
    lv_timer_resume(timer);
}

void ui_level_box_hide(void)
{
    if (!timer)
        return;
    for (int i = 0; i < UI_LEVEL_BOX_MAX; i++)
        lv_obj_add_flag(cells[i].obj, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(timer);
    shown = 0;
}

bool ui_level_box_is_open(void)
{
    return shown > 0;
}
