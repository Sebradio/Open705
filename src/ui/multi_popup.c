/* The MULTI popup: a column of four places on a popup card at the right of
 * the screen. The screen behind is not dimmed, as stock leaves it. */
#include "multi_popup.h"
#include "popup.h"
#include "theme.h"

/* the card: the right of the screen, top to bottom */
#define X 360
#define Y 0
#define W 120
#define H 272
/* the places, clear of the return key at the card's bottom (popup.h) */
#define PLACE_X 4
#define PLACE_Y 4
#define PLACE_W (W - 8)
#define PLACE_H 52
#define PITCH 56
#define BAR_W 74
_Static_assert(PLACE_Y + (UI_MULTI_PLACES - 1) * PITCH + PLACE_H <= H - 8 - UI_POPUP_RETURN_H - 2,
               "the last place under the return key");

static struct {
    struct ui_multi_item *items;
    int sel;
    ui_multi_adjust_cb adjust;
    lv_obj_t *card;
    lv_obj_t *tile[UI_MULTI_PLACES], *name[UI_MULTI_PLACES], *left[UI_MULTI_PLACES];
    lv_obj_t *value[UI_MULTI_PLACES], *bar[UI_MULTI_PLACES], *fill[UI_MULTI_PLACES];
} mp;

static void closed(void)
{
    mp.card = 0;                        /* the objects went with the card */
}

/* place @k as it is now: lit when selected */
static void show(int k)
{
    struct ui_multi_item *it = &mp.items[k];
    bool sel = k == mp.sel;

    if (!mp.tile[k])
        return;
    ui_tile_style(mp.tile[k], sel ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_obj_set_style_text_color(mp.name[k], ui_c(sel ? UI_BG0 : UI_FG), 0);
    lv_obj_set_style_text_color(mp.left[k], ui_c(sel ? 0x0A2832 : UI_DIM), 0);
    lv_obj_set_style_text_color(mp.value[k], ui_c(sel ? UI_BG0 : UI_FG), 0);
    if (lv_strcmp(lv_label_get_text(mp.left[k]), it->left))
        lv_label_set_text(mp.left[k], it->left);
    if (lv_strcmp(lv_label_get_text(mp.value[k]), it->value))
        lv_label_set_text(mp.value[k], it->value);
    if (it->level >= 0) {
        int lv = it->level > 100 ? 100 : it->level;

        lv_obj_remove_flag(mp.bar[k], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(mp.fill[k], lv * BAR_W / 100 > 0 ? lv * BAR_W / 100 : 1);
        lv_obj_set_style_bg_color(mp.fill[k], ui_c(it->amber ? UI_AMBER : sel ? UI_BG0 : UI_CYAN), 0);
    } else {
        lv_obj_add_flag(mp.bar[k], LV_OBJ_FLAG_HIDDEN);
    }
}

static void select_place(int k)
{
    int old = mp.sel;

    mp.sel = k;
    if (old != k)
        show(old);
    show(k);
}

static void on_place(lv_event_t *e)
{
    select_place((int)(intptr_t)lv_event_get_user_data(e));
}

void ui_multi_popup_open(struct ui_multi_item *items, ui_multi_adjust_cb adjust)
{
    mp.card = ui_popup_open(X, Y, W, H, "", closed);
    /* stock leaves the screen behind as it is: the dimming layer clear */
    lv_obj_set_style_bg_opa(lv_obj_get_parent(mp.card), LV_OPA_TRANSP, 0);
    mp.items = items, mp.adjust = adjust;
    mp.sel = 0;
    for (int k = 0; k < UI_MULTI_PLACES; k++) {
        lv_obj_t *t;

        mp.tile[k] = 0;
        if (!items[k].name)
            continue;                   /* an empty place */
        t = ui_box(mp.card, PLACE_X, PLACE_Y + k * PITCH, PLACE_W, PLACE_H);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(t, ui_c(0x34445C), LV_STATE_PRESSED);
        lv_obj_add_event_cb(t, on_place, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        mp.tile[k] = t;
        mp.name[k] = ui_text(t, &ui_font_semi_14, UI_FG, items[k].name);
        lv_obj_align(mp.name[k], LV_ALIGN_TOP_MID, 0, 2);
        mp.bar[k] = ui_box(t, (PLACE_W - BAR_W) / 2, 22, BAR_W, 6);
        lv_obj_set_style_bg_opa(mp.bar[k], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(mp.bar[k], ui_c(0x283244), 0);
        lv_obj_set_style_radius(mp.bar[k], 1, 0);
        mp.fill[k] = ui_box(mp.bar[k], 0, 0, 1, 6);
        lv_obj_set_style_bg_opa(mp.fill[k], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(mp.fill[k], 1, 0);
        mp.left[k] = ui_text(t, &ui_font_semi_12, UI_DIM, "");
        lv_obj_align(mp.left[k], LV_ALIGN_BOTTOM_LEFT, 6, -3);
        mp.value[k] = ui_text(t, &ui_font_semi_14, UI_FG, "");
        lv_obj_align(mp.value[k], LV_ALIGN_BOTTOM_RIGHT, -6, -2);
    }
    while (mp.sel < UI_MULTI_PLACES - 1 && !mp.tile[mp.sel])
        mp.sel++;                       /* the first that is there */
    for (int k = 0; k < UI_MULTI_PLACES; k++)
        show(k);
}

bool ui_multi_popup_is_open(void)
{
    return mp.card != 0;
}

void ui_multi_popup_turn(int steps)
{
    if (!mp.card || !steps || !mp.tile[mp.sel])
        return;
    if (mp.adjust)
        mp.adjust(mp.sel, steps);
    show(mp.sel);
}

void ui_multi_popup_push(void)
{
    if (mp.card)
        ui_popup_close();
}

void ui_multi_popup_refresh(void)
{
    if (!mp.card)
        return;
    for (int k = 0; k < UI_MULTI_PLACES; k++)
        show(k);
}
