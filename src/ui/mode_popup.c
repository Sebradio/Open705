/* The mode popup and the filter popup: tiles on a popup card. A filter
 * tile draws its passband (a trapezoid as wide as the bandwidth, relative
 * to the widest filter) in its LV_EVENT_DRAW_MAIN_END handler. */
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
#define MODE_H 132                      /* title, two rows of 44 */
#define FILTER_H 118                    /* title, one row of 80 */
_Static_assert(14 + 3 * 88 + 82 <= TILES_END, "mode tiles under the return key");
_Static_assert(14 + 2 * 118 + 110 <= TILES_END, "filter tiles under the return key");

static void (*chosen_cb)(int i);       /* the open popup's: a mode or a filter */
static int max_bw;                      /* the widest filter: full tile width */

/* The tiles, kept while the popup is open: a mode or filter touched is
 * marked in place, as the popup stays open to try another. md[] holds the
 * page shown: md[i] is mode page * UI_MODE_PAGE + i. */
static struct {
    lv_obj_t *tile, *name, *sub;
    bool enabled;
} md[UI_MODE_PAGE];
static struct {
    lv_obj_t *tile, *name, *bw;
    bool enabled;
} fil[UI_FILTER_MAX];
static int nmd, nfil, md_cur = -1, fil_cur = -1;
static const struct ui_mode_item *md_items;     /* all the modes (the caller's) */
static int md_all, page, ntabs;                 /* their number; the page shown; tabs (0: one page) */
static lv_obj_t *md_card, *tab[UI_MODE_MAX / UI_MODE_PAGE];

/* tile user data: index | FILTER_BIT for filters */
#define FILTER_BIT 0x100

static void closed(void)
{
    nmd = nfil = 0;                     /* the objects went with the card */
    md_cur = fil_cur = -1;
    md_card = tab[0] = tab[1] = 0;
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
    lv_obj_set_style_text_color(md[i].name, ui_c(!en ? UI_FAINT : cur ? UI_BG0 : UI_FG), 0);
    if (md[i].sub)
        lv_obj_set_style_text_color(md[i].sub, ui_c(!en ? UI_FAINT : cur ? 0x0A2832 : UI_DIM), 0);
}

/* filter tile @i as it is now: dim, current (amber, its passband amber) or not */
static void show_filter(int i)
{
    bool cur = i == fil_cur, en = fil[i].enabled;

    ui_tile_style(fil[i].tile, !en ? UI_TILE_OFF : cur ? UI_TILE_AMBER : UI_TILE_NORMAL);
    enable_tile(fil[i].tile, en);
    if (cur)
        lv_obj_add_state(fil[i].tile, LV_STATE_CHECKED);    /* draw_passband: amber */
    else
        lv_obj_remove_state(fil[i].tile, LV_STATE_CHECKED);
    lv_obj_set_style_text_color(fil[i].name, ui_c(!en ? UI_FAINT : cur ? UI_AMBER : UI_DIM), 0);
    lv_obj_set_style_text_color(fil[i].bw, ui_c(en ? UI_FG : UI_FAINT), 0);
    lv_obj_invalidate(fil[i].tile);
}

/* a touch marks the mode or filter and tells the caller; the popup stays
 * open (the return key, a touch outside or EXIT closes it) */
static void on_tile(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e), old;

    if (v & FILTER_BIT) {
        old = fil_cur;
        fil_cur = v & 0xFF;
        if (old >= 0 && old < nfil)
            show_filter(old);
        show_filter(fil_cur);
        if (chosen_cb)
            chosen_cb(fil_cur);
    } else {
        old = md_cur - page * UI_MODE_PAGE;     /* its tile, if on this page */
        md_cur = v;
        if (old >= 0 && old < nmd)
            show_mode(old);
        show_mode(v - page * UI_MODE_PAGE);
        if (chosen_cb)
            chosen_cb(md_cur);
    }
}

/* the passband of a filter tile; its bandwidth is in the object's user data */
static void draw_passband(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    int bw = (int)(intptr_t)lv_obj_get_user_data(o);
    bool on = lv_obj_has_state(o, LV_STATE_CHECKED);
    lv_color_t col = ui_c(on ? UI_AMBER : UI_CYAN);
    lv_draw_triangle_dsc_t tri;
    lv_draw_line_dsc_t line;
    lv_area_t a;
    int cx, half, top, base, slope = 7;

    if (!bw || !max_bw)
        return;
    lv_obj_get_coords(o, &a);
    cx = (a.x1 + a.x2) / 2;
    half = (lv_area_get_width(&a) / 2 - 10) * bw / max_bw;
    top = a.y1 + 34;
    base = a.y2 - 9;

    /* the body: two triangles and the middle, translucent */
    lv_draw_triangle_dsc_init(&tri);
    tri.bg_color = col;
    tri.bg_opa = LV_OPA_30;
    tri.p[0].x = cx - half, tri.p[0].y = base;
    tri.p[1].x = cx - half + slope, tri.p[1].y = top;
    tri.p[2].x = cx + half - slope, tri.p[2].y = top;
    lv_draw_triangle(layer, &tri);
    tri.p[0].x = cx - half, tri.p[0].y = base;
    tri.p[1].x = cx + half - slope, tri.p[1].y = top;
    tri.p[2].x = cx + half, tri.p[2].y = base;
    lv_draw_triangle(layer, &tri);

    /* its outline and the base line */
    lv_draw_line_dsc_init(&line);
    line.color = col;
    line.width = 1;
    line.p1.x = cx - half, line.p1.y = base, line.p2.x = cx - half + slope, line.p2.y = top;
    lv_draw_line(layer, &line);
    line.p1 = line.p2, line.p2.x = cx + half - slope;
    lv_draw_line(layer, &line);
    line.p1 = line.p2, line.p2.x = cx + half, line.p2.y = base;
    lv_draw_line(layer, &line);
    line.color = ui_c(UI_DIM);
    line.p1.x = a.x1 + 8, line.p1.y = base, line.p2.x = a.x2 - 8, line.p2.y = base;
    lv_draw_line(layer, &line);
}

static lv_obj_t *tile(lv_obj_t *card, int x, int y, int w, int h, int value)
{
    lv_obj_t *t = ui_box(card, x, y, w, h);

    lv_obj_set_style_bg_color(t, ui_c(0x34445C), LV_STATE_PRESSED);
    lv_obj_add_event_cb(t, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)value);
    return t;
}

/* the top right of the card: band and frequency */
static void where_label(lv_obj_t *card, const char *where)
{
    lv_obj_t *l;

    if (where) {
        l = ui_text(card, &ui_font_semi_14, UI_DIM, where);
        lv_obj_align(l, LV_ALIGN_TOP_RIGHT, -12, 8);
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
        lv_obj_t *t = tile(md_card, 14 + i % 4 * 88, 30 + i / 4 * 50, 82, 44, m);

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
                                    ui_c(i == p ? UI_BG0 : UI_FG), 0);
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
        lv_obj_t *t = ui_box(card, 86 + i * 32, 5, 26, 21), *l;     /* clear of the title */

        lv_obj_set_ext_click_area(t, 4);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(t, ui_c(0x34445C), LV_STATE_PRESSED);
        lv_obj_add_event_cb(t, on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        l = ui_text(t, &ui_font_bold_16, UI_FG, i ? "2" : "1");
        lv_obj_center(l);
        tab[i] = t;
    }
    show_page(current >= 0 && current < md_all ? current / UI_MODE_PAGE : 0);
}

void ui_filter_popup_open(const char *title, const struct ui_filter_item *f, int n,
                          int current, const char *where, void (*chosen)(int filter))
{
    lv_obj_t *card = ui_popup_open(X, BOTTOM - FILTER_H, W, FILTER_H, title, closed);
    char bw[12];

    chosen_cb = chosen;
    where_label(card, where);

    /* one row of up to three, each with its passband, drawn relative to
     * the widest */
    nfil = n < UI_FILTER_MAX ? n : UI_FILTER_MAX;
    fil_cur = current;
    max_bw = 0;
    for (int i = 0; i < nfil; i++)
        if (f[i].bw_hz > max_bw)
            max_bw = f[i].bw_hz;
    for (int i = 0; i < nfil; i++) {
        int hz = f[i].bw_hz;
        lv_obj_t *t = tile(card, 14 + i * 118, 30, 110, 80, i | FILTER_BIT);

        lv_obj_set_user_data(t, (void *)(intptr_t)hz);      /* draw_passband's */
        lv_obj_add_event_cb(t, draw_passband, LV_EVENT_DRAW_MAIN_END, 0);
        fil[i].tile = t;
        fil[i].enabled = f[i].enabled;
        fil[i].name = ui_text(t, &ui_font_semi_14, UI_DIM, f[i].name);
        lv_obj_set_pos(fil[i].name, 10, 8);
        if (hz >= 1000)
            lv_snprintf(bw, sizeof bw, "%d.%dk", hz / 1000, hz % 1000 / 100);
        else
            lv_snprintf(bw, sizeof bw, "%d", hz);
        fil[i].bw = ui_text(t, &ui_font_bold_18, UI_FG, hz ? bw : "-");
        lv_obj_align(fil[i].bw, LV_ALIGN_TOP_RIGHT, -10, 6);
        show_filter(i);
    }
}
