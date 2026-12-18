/* The band popup: a grid of tiles on a popup card, as the stock band
 * stacking register screen, and on its second page a keypad for typing a
 * frequency in (F-INP). The tiles are the mode popup's (ui_tile_style). */
#include "band_popup.h"
#include "popup.h"
#include "theme.h"

#define X 8
#define Y 4
#define W 464
#define H 264
#define TOP 54                          /* the pages, under the title row and its line */
#define TAB_X 252                       /* the two tabs: as tall as the keys */
#define TAB_W 100
#define TAB_H 44
#define ROW 52                          /* key to key, down; the keys ROW - 6 high */

#define FINP_MAX 10                     /* the most characters typed */

/* where each key goes: column, row; the three band columns, then the
 * column of the others (FM RADIO, AIR BAND, GENE), as the stock screen */
static const uint8_t place[UI_BAND_KEYS][2] = {
    { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 },
    { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 },
    { 0, 2 }, { 1, 2 }, { 2, 2 }, { 3, 2 },
    { 0, 3 }, { 1, 3 }, { 2, 3 },
};

static struct ui_band_cbs cbs;
static lv_obj_t *page[2];               /* BAND, F-INP */
static lv_obj_t *tab[2], *tab_text[2], *tab_line[2];
static lv_obj_t *where_l;               /* the mode and frequency, on BAND */
static lv_obj_t *finp_box;              /* what is typed, in its place on F-INP */
static const char *where_s;
static lv_obj_t *ret;                   /* the card's return key, moved with the page */
static lv_obj_t *finp_value;
static char finp[FINP_MAX + 1];
static int finp_len;
static bool finp_bad;                   /* the number was not taken: red */

/* ------------------------------------------------------------ the pages */

static void show_page(int p)
{
    for (int i = 0; i < 2; i++) {
        if (i == p)
            lv_obj_remove_flag(page[i], LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(page[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(tab_text[i], ui_c(i == p ? UI_CYAN : UI_DIM), 0);
        if (i == p)
            lv_obj_remove_flag(tab_line[i], LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(tab_line[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (where_l) {                      /* the typed number takes the frequency's place */
        if (p)
            lv_obj_add_flag(where_l, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_remove_flag(where_l, LV_OBJ_FLAG_HIDDEN);
    }
    if (p)
        lv_obj_remove_flag(finp_box, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(finp_box, LV_OBJ_FLAG_HIDDEN);
    /* the return key: the last band row's fourth place; under ENT */
    if (p)
        ui_popup_place_return(362, TOP + 3 * ROW, 90, ROW - 6);
    else
        ui_popup_place_return(14 + 3 * 110, TOP + 3 * ROW, 104, ROW - 6);
    lv_obj_move_foreground(ret);
}

static void on_tab(lv_event_t *e)
{
    show_page((int)(intptr_t)lv_event_get_user_data(e));
}

/* a tab: its name, and under it, on the page shown, a cyan line; no
 * tile around it, so it does not look like the keys */
static void tab_at(lv_obj_t *card, int i, const char *name)
{
    lv_obj_t *t = ui_box(card, TAB_X + i * TAB_W, 4, TAB_W, TAB_H);

    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t, on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    tab_text[i] = ui_text(t, &ui_font_bold_18, UI_DIM, name);
    lv_obj_align(tab_text[i], LV_ALIGN_CENTER, 0, -3);
    tab_line[i] = ui_box(t, 0, 0, TAB_W - 24, 4);
    lv_obj_set_style_bg_color(tab_line[i], ui_c(UI_CYAN), 0);
    lv_obj_set_style_bg_opa(tab_line[i], LV_OPA_COVER, 0);
    lv_obj_set_style_radius(tab_line[i], 2, 0);
    lv_obj_align(tab_line[i], LV_ALIGN_BOTTOM_MID, 0, 0);
    tab[i] = t;
}

/* a clickable tile: @cb with @arg, @text in the middle in @font */
static lv_obj_t *tile(lv_obj_t *parent, int x, int y, int w, int h, const char *text,
                      const lv_font_t *font, lv_event_cb_t cb, intptr_t arg)
{
    lv_obj_t *t = ui_box(parent, x, y, w, h), *l;

    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, (void *)arg);
    ui_tile_style(t, UI_TILE_NORMAL);
    l = ui_text(t, font, UI_FG, text);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    return t;
}

/* a page: a see-through box over the card below the title row */
static lv_obj_t *page_box(lv_obj_t *card)
{
    lv_obj_t *p = ui_box(card, 0, TOP, W, H - TOP);

    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    return p;
}

/* ------------------------------------------------------------ BAND */

static void on_band(lv_event_t *e)
{
    int key = (int)(intptr_t)lv_event_get_user_data(e);
    void (*cb)(int) = cbs.chosen;

    ui_popup_close();
    if (cb)
        cb(key);
}

static void band_page(lv_obj_t *p, const struct ui_band_item *items, int current)
{
    for (int i = 0; i < UI_BAND_KEYS; i++) {
        const struct ui_band_item *it = &items[i];
        int col = place[i][0], row = place[i][1];
        lv_obj_t *t, *l;
        char text[24];
        char *sp;

        /* "FM RADIO": two lines in a smaller font, as the stock key */
        lv_snprintf(text, sizeof text, "%s", it->name);
        for (sp = text; *sp && *sp != ' '; sp++)
            ;
        if (*sp)
            *sp = '\n';
        else
            sp = 0;
        t = tile(p, 14 + col * 110, row * ROW, 104, ROW - 6, text,
                 sp ? &ui_font_semi_14 : &ui_font_bold_18, on_band, i);
        if (!it->enabled) {             /* dim, and nothing happens */
            lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
            ui_tile_style(t, UI_TILE_OFF);
            l = lv_obj_get_child(t, 0);
            lv_obj_set_style_text_color(l, ui_c(UI_FAINT), 0);
        } else if (i == current) {
            ui_tile_style(t, UI_TILE_CYAN);
        }
    }
}

/* ------------------------------------------------------------ F-INP */

uint32_t ui_finp_hz(const char *s, int unit)
{
    uint32_t whole = 0, frac = 0, scale;  /* frac: in units of 1/1000000 */
    uint32_t place_ = 100000;
    bool point = false, digits = false;

    for (; *s >= '0' && *s <= '9'; s++, digits = true) {
        if (whole > 400000000u / 10)
            return 0;
        whole = whole * 10 + (uint32_t)(*s - '0');
    }
    if (*s == '.') {
        point = true;
        for (s++; *s >= '0' && *s <= '9'; s++, digits = true) {
            frac += (uint32_t)(*s - '0') * place_;
            place_ /= 10;
        }
    }
    if (*s || !digits)
        return 0;
    if (unit == 'E')
        unit = point || whole <= UI_FINP_MHZ_MAX ? 'M' : 'K';
    scale = unit == 'M' ? 1000000 : 1000;
    if (whole > 4000000000u / scale)
        return 0;
    return whole * scale + frac / (1000000 / scale);
}

static void finp_show(void)
{
    char b[FINP_MAX + 2];
    int i;

    if (!finp_len && where_s) {         /* nothing typed: where the radio is, dim */
        lv_label_set_text(finp_value, where_s);
        lv_obj_set_style_text_font(finp_value, &ui_font_semi_14, 0);
        lv_obj_set_style_text_color(finp_value, ui_c(UI_DIM), 0);
        return;
    }
    for (i = 0; i < finp_len; i++)
        b[i] = finp[i];
    if (finp_len < FINP_MAX && !finp_bad)
        b[i++] = '_';
    b[i] = 0;
    lv_label_set_text(finp_value, b);
    lv_obj_set_style_text_font(finp_value, &ui_font_bold_18, 0);
    lv_obj_set_style_text_color(finp_value, ui_c(finp_bad ? UI_RED : UI_AMBER), 0);
}

static void on_finp(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);

    if (k == 'M' || k == 'K' || k == 'E') {
        uint32_t hz;

        finp[finp_len] = 0;
        hz = ui_finp_hz(finp, k);
        if (hz && cbs.typed && cbs.typed(hz)) {
            ui_popup_close();
            return;
        }
        finp_bad = finp_len > 0;
    } else {
        if (finp_bad) {                 /* a key after a red number starts again */
            finp_len = 0;
            finp_bad = false;
        }
        if (k == '\b') {
            if (finp_len)
                finp_len--;
        } else if (k == 'C') {
            finp_len = 0;
        } else if (finp_len < FINP_MAX) {
            bool has_point = false;

            for (int i = 0; i < finp_len; i++)
                has_point |= finp[i] == '.';
            if (k != '.' || !has_point)
                finp[finp_len++] = (char)k;
        }
    }
    finp_show();
}

/* the keys on @p; the number in the title row of @card, after BAND */
static void finp_page(lv_obj_t *card, lv_obj_t *p)
{
    static const char keys[12] = "123456789.0\b";
    char b[2] = { 0, 0 };

    finp_len = 0;
    finp_bad = false;
    finp_box = ui_box(card, 72, 9, TAB_X - 84, 34);
    ui_panel_style(finp_box, 4, 0x0A0E14, 0x0A0E14, UI_EDGE);
    finp_value = ui_text(finp_box, &ui_font_bold_18, UI_AMBER, "");
    lv_obj_align(finp_value, LV_ALIGN_RIGHT_MID, -8, 0);

    for (int i = 0; i < 12; i++) {      /* 1 2 3 / 4 5 6 / 7 8 9 / . 0 DEL */
        b[0] = keys[i];
        tile(p, 14 + i % 3 * 84, i / 3 * ROW, 78, ROW - 6, keys[i] == '\b' ? "DEL" : b,
             &ui_font_bold_18, on_finp, keys[i]);
    }
    tile(p, 266, 0, 90, ROW - 6, "MHz", &ui_font_bold_16, on_finp, 'M');
    tile(p, 266, ROW, 90, ROW - 6, "kHz", &ui_font_bold_16, on_finp, 'K');
    tile(p, 266, 3 * ROW, 90, ROW - 6, "CLR", &ui_font_bold_16, on_finp, 'C');
    ui_tile_style(tile(p, 362, 0, 90, 3 * ROW - 6, "ENT", &ui_font_bold_16, on_finp, 'E'),
                  UI_TILE_CYAN);
    finp_show();
}

/* ------------------------------------------------------------ the popup */

void ui_band_popup_open(const struct ui_band_item *items, int current, const char *where,
                        const struct ui_band_cbs *c)
{
    lv_obj_t *card = ui_popup_open(X, Y, W, H, "BAND", 0);
    lv_obj_t *l;

    cbs = *c;
    where_s = where;
    where_l = 0;
    lv_obj_set_y(lv_obj_get_child(card, 0), 15);   /* ui_popup_push(): the title ... */
    ret = lv_obj_get_child(card, 1);                /* ... then the return key */
    if (where) {
        where_l = ui_text(card, &ui_font_semi_14, UI_DIM, where);
        lv_obj_set_pos(where_l, 80, 18);
    }
    tab_at(card, 0, "BAND");
    tab_at(card, 1, "F-INP");
    l = ui_box(card, 10, TOP - 6, W - 20, 1);       /* the line under the title row */
    lv_obj_set_style_bg_color(l, ui_c(UI_EDGE), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    page[0] = page_box(card);
    page[1] = page_box(card);
    band_page(page[0], items, current);
    finp_page(card, page[1]);
    show_page(0);
}
