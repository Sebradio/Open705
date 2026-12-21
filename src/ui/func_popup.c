/* The FUNC popup: a row of four tiles on a popup card, in the mode and
 * band popups' tile style. A tile is lit (cyan) while its function is on.
 * The tiles' objects are kept so a touch can change a tile in place. */
#include "func_popup.h"
#include "popup.h"
#include "theme.h"

/* The card sits at the bottom of the screen, over the scope; the tiles
 * keep clear of the return key at its bottom right (popup.h). */
#define X 8
#define W 464
#define H 104                           /* one row; each more ROW_H */
#define ROW_H 68
#define PER_ROW 4
_Static_assert(14 + 3 * 88 + 82 <= W - 10 - UI_POPUP_RETURN_W - 6, "tiles under the return key");

static struct {
    lv_obj_t *tile, *name, *value;
} tiles[UI_FUNC_MAX];
static int ntiles;
static void (*tapped_cb)(int i);
static void (*held_cb)(int i);
static bool held_fired;

static void closed(void)
{
    ntiles = 0;                         /* the objects went with the card */
    tapped_cb = 0;
    held_cb = 0;
    held_fired = false;
}

static void on_tile(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);

    if (held_fired) {
        held_fired = false;
        return;
    }
    if (tapped_cb)
        tapped_cb(i);
}

static void on_tile_hold(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);

    if (held_cb) {
        held_fired = true;
        held_cb(i);
    }
}

void ui_func_popup_on_hold(void (*held)(int i))
{
    held_cb = held;
}

void ui_func_popup_set(int i, const struct ui_func_item *it)
{
    bool lit;

    if (i < 0 || i >= ntiles)
        return;
    lit = it->enabled && it->on;
    ui_tile_style(tiles[i].tile, !it->enabled ? UI_TILE_OFF : lit ? UI_TILE_CYAN : UI_TILE_NORMAL);
    if (it->enabled)
        lv_obj_add_flag(tiles[i].tile, LV_OBJ_FLAG_CLICKABLE);
    else
        lv_obj_remove_flag(tiles[i].tile, LV_OBJ_FLAG_CLICKABLE);
    lv_label_set_text(tiles[i].name, it->name);
    lv_obj_set_style_text_color(tiles[i].name, ui_c(!it->enabled ? UI_FAINT : UI_FG), 0);
    lv_label_set_text(tiles[i].value, it->enabled ? it->value : "-");
    lv_obj_set_style_text_color(tiles[i].value,
                                ui_c(!it->enabled ? UI_FAINT : lit ? 0xC8E4FF : UI_DIM), 0);
}

void ui_func_popup_open(const struct ui_func_item *items, int n, const char *where,
                        void (*tapped)(int i))
{
    int rows = n > PER_ROW ? 2 : 1, h = H + (rows - 1) * ROW_H;
    lv_obj_t *card = ui_popup_open(X, 268 - h, W, h, "FUNCTION", closed);
    lv_obj_t *l;

    tapped_cb = tapped;
    held_cb = 0;
    held_fired = false;
    if (where) {
        l = ui_text(card, &ui_font_semi_14, UI_DIM, where);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 8);
    }
    ntiles = n < UI_FUNC_MAX ? n : UI_FUNC_MAX;
    for (int i = 0; i < ntiles; i++) {
        lv_obj_t *t = ui_box(card, 14 + i % PER_ROW * 88, 30 + i / PER_ROW * ROW_H, 82, 64);

        lv_obj_add_event_cb(t, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(t, on_tile_hold, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        tiles[i].tile = t;
        tiles[i].name = ui_text(t, &ui_font_bold_16, UI_FG, "");
        lv_obj_align(tiles[i].name, LV_ALIGN_CENTER, 0, -11);
        tiles[i].value = ui_text(t, &ui_font_semi_14, UI_DIM, "");
        lv_obj_align(tiles[i].value, LV_ALIGN_CENTER, 0, 13);
        ui_func_popup_set(i, &items[i]);
    }
}
