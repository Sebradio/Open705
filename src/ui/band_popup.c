/* The band popup: a grid of tiles on a popup card, as the stock band
 * stacking register screen. The tiles are the mode popup's (ui_tile_style). */
#include "band_popup.h"
#include "popup.h"
#include "theme.h"

#define X 8
#define Y 4
#define W 464
#define H 264

/* where each key goes: column, row; the three band columns, then the
 * column of the others (FM RADIO, AIR BAND, GENE), as the stock screen */
static const uint8_t place[UI_BAND_KEYS][2] = {
    { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 },
    { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 },
    { 0, 2 }, { 1, 2 }, { 2, 2 }, { 3, 2 },
    { 0, 3 }, { 1, 3 }, { 2, 3 },
};

static void (*chosen_cb)(int key);

static void on_tile(lv_event_t *e)
{
    int key = (int)(intptr_t)lv_event_get_user_data(e);
    void (*cb)(int) = chosen_cb;

    ui_popup_close();
    if (cb)
        cb(key);
}

void ui_band_popup_open(const struct ui_band_item *items, int current, const char *where,
                        void (*chosen)(int key))
{
    lv_obj_t *card = ui_popup_open(X, Y, W, H, "BAND", 0);
    lv_obj_t *l;

    chosen_cb = chosen;
    if (where) {
        l = ui_text(card, &ui_font_semi_14, UI_DIM, where);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 8);
    }
    for (int i = 0; i < UI_BAND_KEYS; i++) {
        const struct ui_band_item *it = &items[i];
        bool cur = i == current;
        int col = place[i][0], row = place[i][1];
        lv_obj_t *t = ui_box(card, 14 + col * 110, 32 + row * 52, 104, 46);
        char text[24];
        char *sp;

        ui_tile_style(t, !it->enabled ? UI_TILE_OFF : cur ? UI_TILE_CYAN : UI_TILE_NORMAL);
        if (it->enabled) {
            lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(t, ui_c(0x34445C), LV_STATE_PRESSED);
            lv_obj_add_event_cb(t, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        /* "FM RADIO": two lines in a smaller font, as the stock key */
        lv_snprintf(text, sizeof text, "%s", it->name);
        for (sp = text; *sp && *sp != ' '; sp++)
            ;
        if (*sp)
            *sp = '\n';
        else
            sp = 0;
        l = ui_text(t, sp ? &ui_font_semi_14 : &ui_font_bold_18,
                    !it->enabled ? UI_FAINT : cur ? UI_BG0 : UI_FG, text);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    }
}
