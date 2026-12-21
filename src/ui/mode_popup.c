/* The mode popup: tiles on a popup card (the filter popup is
 * filter_popup.c). */
#include "mode_popup.h"
#include "popup.h"
#include "theme.h"

/* Both cards sit at the bottom of the screen, over the scope, so the
 * frequency stays in sight. The tiles keep clear of the return key at the
 * bottom right (popup.h): they end at TILES_END. */
#define X 8
#define W 464
#define BOTTOM 268                      /* the cards' bottom edge */
#define TILES_END (W - 10 - UI_POPUP_RETURN_W - 6)
#define MODE_H 148                      /* title + big page tabs, two rows of 44 */
_Static_assert(14 + 3 * 88 + 82 <= TILES_END, "mode tiles under the return key");

static void (*chosen_cb)(int i);       /* the open popup's: the mode touched */

/* The tiles, kept while the popup is open: a mode touched is
 * marked in place, as the popup stays open to try another. md[] holds the
 * page shown: md[i] is mode page * UI_MODE_PAGE + i. */
static struct {
    lv_obj_t *tile, *name, *sub;
    bool enabled;
} md[UI_MODE_PAGE];
static int nmd, md_cur = -1;
static const struct ui_mode_item *md_items;     /* all the modes (the caller's) */
static int md_all, page, ntabs;                 /* their number; the page shown; tabs (0: one page) */
static lv_obj_t *md_card, *tab[UI_MODE_MAX / UI_MODE_PAGE];

static void closed(void)
{
    nmd = 0;                            /* the objects went with the card */
    md_cur = -1;
    md_card = 0;
    for (int i = 0; i < UI_MODE_MAX / UI_MODE_PAGE; i++)
        tab[i] = 0;
}

static void enable_tile(lv_obj_t *t, bool enabled)
{
    if (enabled)
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    else
        lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
}

/* mode tile @i of the page as it is now: dim, current (cyan) or not */
static void show_mode(int i)
{
    bool cur = page * UI_MODE_PAGE + i == md_cur, en = md[i].enabled;

    ui_tile_style(md[i].tile, !en ? UI_TILE_OFF : cur ? UI_TILE_CYAN : UI_TILE_NORMAL);
    enable_tile(md[i].tile, en);
    lv_obj_set_style_text_color(md[i].name, ui_c(!en ? UI_FAINT : UI_FG), 0);
    if (md[i].sub)
        lv_obj_set_style_text_color(md[i].sub, ui_c(!en ? UI_FAINT : cur ? 0xC8E4FF : UI_DIM), 0);
}

/* a touch marks the mode and tells the caller; the popup stays open (the
 * return key, a touch outside or EXIT closes it) */
static void on_tile(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e), old;

    old = md_cur - page * UI_MODE_PAGE;     /* its tile, if on this page */
    md_cur = v;
    if (old >= 0 && old < nmd)
        show_mode(old);
    show_mode(v - page * UI_MODE_PAGE);
    if (chosen_cb)
        chosen_cb(md_cur);
}

static lv_obj_t *tile(lv_obj_t *card, int x, int y, int w, int h, int value)
{
    lv_obj_t *t = ui_box(card, x, y, w, h);

    lv_obj_add_event_cb(t, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)value);
    return t;
}

/* the top right of the card: band and frequency */
static void where_label(lv_obj_t *card, const char *where)
{
    lv_obj_t *l;

    if (where) {
        l = ui_text(card, &ui_font_semi_14, UI_DIM, where);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 14);
    }
}

/* the tiles of page @p, those of the page before gone */
static void show_page(int p)
{
    for (int i = 0; i < nmd; i++)
        lv_obj_delete(md[i].tile);
    page = p;
    nmd = md_all - p * UI_MODE_PAGE;
    if (nmd > UI_MODE_PAGE)
        nmd = UI_MODE_PAGE;

    /* two rows of four */
    for (int i = 0; i < nmd; i++) {
        int m = p * UI_MODE_PAGE + i;
        const struct ui_mode_item *it = &md_items[m];
        lv_obj_t *t = tile(md_card, 14 + i % 4 * 88, 46 + i / 4 * 50, 82, 44, m);

        md[i].tile = t;
        md[i].enabled = it->enabled;
        md[i].name = ui_text(t, &ui_font_bold_16, UI_FG, it->name);
        lv_obj_align(md[i].name, LV_ALIGN_CENTER, 0, it->sub ? -7 : 0);
        md[i].sub = 0;
        if (it->sub) {
            md[i].sub = ui_text(t, &ui_font_semi_12, UI_DIM, it->sub);
            lv_obj_align(md[i].sub, LV_ALIGN_CENTER, 0, 10);
        }
        show_mode(i);
    }
    for (int i = 0; i < ntabs; i++) {
        ui_tile_style(tab[i], i == p ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_set_style_text_color(lv_obj_get_child(tab[i], 0),
                                    ui_c(UI_FG), 0);
    }
}

static void on_tab(lv_event_t *e)
{
    int p = (int)(intptr_t)lv_event_get_user_data(e);

    if (p != page)
        show_page(p);
}

void ui_mode_popup_open(const struct ui_mode_item *modes, int n, int current,
                        const char *where, void (*chosen)(int mode))
{
    lv_obj_t *card = ui_popup_open(X, BOTTOM - MODE_H, W, MODE_H, "MODE", closed);

    chosen_cb = chosen;
    where_label(card, where);
    md_card = card;
    md_items = modes;
    md_all = n < UI_MODE_MAX ? n : UI_MODE_MAX;
    md_cur = current;
    nmd = 0;

    /* the page tabs beside the title, when there is more than one page */
    ntabs = (md_all + UI_MODE_PAGE - 1) / UI_MODE_PAGE;
    if (ntabs < 2)
        ntabs = 0;
    for (int i = 0; i < ntabs; i++) {
        lv_obj_t *t = ui_box(card, 80 + i * 64, 6, 56, 34), *l;     /* large touch targets beside title */

        lv_obj_set_ext_click_area(t, 6);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        static const char *const tab_lbl[3] = { "1", "2", "3" };
        l = ui_text(t, &ui_font_bold_16, UI_FG, i < 3 ? tab_lbl[i] : "+");
        lv_obj_center(l);
        tab[i] = t;
    }
    show_page(current >= 0 && current < md_all ? current / UI_MODE_PAGE : 0);
}
