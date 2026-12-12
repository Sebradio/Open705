/* The TS popup: a 4-column grid of step tiles in the band popup's style.
 * The tiles are kept while it is open, so a touch marks its tile in place. */
#include "popup.h"
#include "theme.h"
#include "ts_popup.h"

/* The card sits at the bottom of the screen, over the scope. Two rows of
 * 40: the top one of seven, the other of six, clear of the return key at
 * the bottom right (popup.h). */
#define X 8
#define W 464
#define H 124
#define Y (268 - H)
#define COLS 7
#define PITCH 58                        /* a tile and the gap */
#define TILE_W 54
_Static_assert(14 + (UI_TS_MAX - COLS - 1) * PITCH + TILE_W <= W - 10 - UI_POPUP_RETURN_W - 6,
               "the second row under the return key");

static struct {
    lv_obj_t *tile, *label;
} tiles[UI_TS_MAX];
static int ntiles, cur = -1;
static void (*chosen_cb)(int i);

static void closed(void)
{
    ntiles = 0;                         /* the objects went with the card */
    cur = -1;
    chosen_cb = 0;
}

static void show(int i)
{
    bool c = i == cur;

    ui_tile_style(tiles[i].tile, c ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_obj_set_style_text_color(tiles[i].label, ui_c(c ? UI_BG0 : UI_FG), 0);
}

static void on_tile(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e), old = cur;

    cur = i;
    if (old >= 0 && old < ntiles)
        show(old);
    show(i);
    if (chosen_cb)
        chosen_cb(i);
}

void ui_ts_popup_open(const char *title, const char *const *names, int n, int current,
                      const char *where, void (*chosen)(int i))
{
    lv_obj_t *card = ui_popup_open(X, Y, W, H, title, closed);

    chosen_cb = chosen;
    if (where) {
        lv_obj_t *l = ui_text(card, &ui_font_semi_14, UI_DIM, where);

        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 8);
    }
    ntiles = n < UI_TS_MAX ? n : UI_TS_MAX;
    cur = current;
    for (int i = 0; i < ntiles; i++) {
        lv_obj_t *t = ui_box(card, 14 + i % COLS * PITCH, 30 + i / COLS * 46, TILE_W, 40);

        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(t, ui_c(0x34445C), LV_STATE_PRESSED);
        lv_obj_add_event_cb(t, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        tiles[i].tile = t;
        tiles[i].label = ui_text(t, &ui_font_bold_16, UI_FG, names[i]);
        lv_obj_align(tiles[i].label, LV_ALIGN_CENTER, 0, 0);
        show(i);
    }
}
