/* The SPAN popup and its keypad (span_popup.h), in the TS popup's style.
 * The objects are kept while it is open, so changes show in place; the
 * keypad lies on top of it (popup.h): when it goes, however it goes, the
 * SPAN popup under it is as it was. */
#include "popup.h"
#include "span_popup.h"
#include "theme.h"

/* The card covers the scope (the frequency stays in sight above it) */
#define X 4
#define Y 96
#define W 472
#define H 172
#define COLS 6
#define PITCH 76
#define TILE_W 70
#define TILE_H 28
#define ROW_Y 34                        /* the presets' first row */
#define LOW_Y 104                       /* WIDTH and FULL */
#define LOW_H 60
_Static_assert(218 + 148 <= W - 10 - UI_POPUP_RETURN_W, "FULL clear of the return key");

static int presets[UI_SPAN_PRESETS], full_khz;
static struct ui_span_view view;
static struct ui_span_cbs cbs;
static bool open_, fine;
static struct {
    lv_obj_t *tile, *label;
} tile[UI_SPAN_PRESETS];
static lv_obj_t *centre_t, *fix_t, *width_v, *width_mode, *full_t, *full_l, *full_cap;
static lv_obj_t *edge_t[2], *edge_v[2];

/* "±2.5k", "±500k", "±2.5M": half the span, as the SPAN key shows it */
static void half_text(char *b, int size, int khz)
{
    if (khz >= 2000 && khz % 2000)
        lv_snprintf(b, size, "\xC2\xB1%d.%dM", khz / 2000, khz % 2000 / 200);
    else if (khz >= 2000)
        lv_snprintf(b, size, "\xC2\xB1%dM", khz / 2000);
    else if (khz % 2)
        lv_snprintf(b, size, "\xC2\xB1%d.5k", khz / 2);
    else
        lv_snprintf(b, size, "\xC2\xB1%dk", khz / 2);
}

/* "4.700 MHz", "250 kHz": the width across */
static void width_text(char *b, int size, int khz)
{
    if (khz >= 1000)
        lv_snprintf(b, size, "%d.%03d MHz", khz / 1000, khz % 1000);
    else
        lv_snprintf(b, size, "%d kHz", khz);
}

/* "7.000000 MHz" */
static void mhz_text(char *b, int size, uint32_t hz)
{
    lv_snprintf(b, size, "%lu.%06lu MHz", (unsigned long)(hz / 1000000), (unsigned long)(hz % 1000000));
}

int ui_span_step(int khz, int steps, bool fine_steps, int max)
{
    if (fine_steps) {                   /* a step in the third digit */
        int step = 1;

        for (int v = khz; v >= 1000; v /= 10)
            step *= 10;
        khz += steps * step;
    } else {                            /* 1, 2, 5, 10, ... then max */
        static const int m[3] = { 1, 2, 5 };

        while (steps > 0) {
            int next = max;

            for (int d = 1; d <= 10000; d *= 10)
                for (int i = 0; i < 3; i++)
                    if (m[i] * d > khz && m[i] * d < next)
                        next = m[i] * d;
            khz = next;
            steps--;
        }
        while (steps < 0) {
            int prev = 1;

            for (int d = 1; d <= 10000; d *= 10)
                for (int i = 0; i < 3; i++)
                    if (m[i] * d < khz && m[i] * d > prev)
                        prev = m[i] * d;
            khz = prev;
            steps++;
        }
    }
    return khz < 1 ? 1 : khz > max ? max : khz;
}

static void closed(void)
{
    open_ = false;                      /* the objects went with the card */
}

static void show(void)
{
    char b[24];

    if (!open_)
        return;
    ui_tile_style(centre_t, view.fix ? UI_TILE_NORMAL : UI_TILE_CYAN);
    ui_tile_style(fix_t, view.fix ? UI_TILE_CYAN : UI_TILE_NORMAL);
    for (int i = 0; i < UI_SPAN_PRESETS; i++) {
        bool off = presets[i] > view.max_khz, cur = presets[i] == view.khz;

        if (view.fix)
            lv_obj_add_flag(tile[i].tile, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_remove_flag(tile[i].tile, LV_OBJ_FLAG_HIDDEN);
        ui_tile_style(tile[i].tile, off ? UI_TILE_OFF : cur ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_set_style_text_color(tile[i].label, ui_c(off ? UI_FAINT : cur ? UI_BG0 : UI_FG), 0);
    }
    for (int k = 0; k < 2; k++) {
        if (view.fix)
            lv_obj_remove_flag(edge_t[k], LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(edge_t[k], LV_OBJ_FLAG_HIDDEN);
        mhz_text(b, sizeof b, k ? view.hi : view.lo);
        lv_label_set_text(edge_v[k], (k ? view.hi : view.lo) ? b : "-");
    }
    width_text(b, sizeof b, view.khz);
    lv_label_set_text(width_v, b);
    lv_label_set_text(width_mode, fine ? "WIDTH (MULTI)  FINE" : "WIDTH (MULTI)  1-2-5");
    {
        bool off = full_khz > view.max_khz, cur = view.khz == full_khz;

        ui_tile_style(full_t, off ? UI_TILE_OFF : cur ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_set_style_text_color(full_l, ui_c(off ? UI_FAINT : cur ? UI_BG0 : UI_FG), 0);
        lv_obj_set_style_text_color(full_cap, ui_c(off ? UI_FAINT : cur ? UI_BG0 : UI_DIM), 0);
    }
}

static void on_preset(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);

    if (presets[i] <= view.max_khz && cbs.span)
        cbs.span(presets[i]);
}

static void on_full(lv_event_t *e)
{
    (void)e;
    if (full_khz <= view.max_khz && cbs.span)
        cbs.span(full_khz);
}

static void on_mode(lv_event_t *e)
{
    if (cbs.fix)
        cbs.fix(lv_event_get_user_data(e) != 0);
}

static void keypad_open(int which);

static void on_edge(lv_event_t *e)
{
    keypad_open((int)(intptr_t)lv_event_get_user_data(e));
}

/* a tile: clickable, pressed look, @cb with @arg, @text in the middle */
static lv_obj_t *tile_at(lv_obj_t *card, int x, int y, int w, int h, const char *text,
                         lv_event_cb_t cb, intptr_t arg, lv_obj_t **label)
{
    lv_obj_t *t = ui_box(card, x, y, w, h), *l;

    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(t, ui_c(0x34445C), LV_STATE_PRESSED);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, (void *)arg);
    ui_tile_style(t, UI_TILE_NORMAL);
    l = ui_text(t, &ui_font_bold_16, UI_FG, text);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    if (label)
        *label = l;
    return t;
}

void ui_span_popup_open(const int *p, int full, const struct ui_span_view *v,
                        const struct ui_span_cbs *c)
{
    lv_obj_t *card, *l;
    char b[16];

    for (int i = 0; i < UI_SPAN_PRESETS; i++)
        presets[i] = p[i];
    full_khz = full;
    view = *v;
    cbs = *c;
    card = ui_popup_open(X, Y, W, H, "SPAN", closed);
    open_ = true;

    centre_t = tile_at(card, W - 196, 4, 90, 24, "CENTER", on_mode, 0, 0);
    fix_t = tile_at(card, W - 100, 4, 90, 24, "FIX", on_mode, 1, 0);
    for (int i = 0; i < UI_SPAN_PRESETS; i++) {
        half_text(b, sizeof b, presets[i]);
        tile[i].tile = tile_at(card, 10 + i % COLS * PITCH, ROW_Y + i / COLS * (TILE_H + 4),
                               TILE_W, TILE_H, b, on_preset, i, &tile[i].label);
    }
    for (int k = 0; k < 2; k++) {       /* FIX: the edges, in the presets' place */
        edge_t[k] = tile_at(card, 10 + k * 228, ROW_Y, 220, 2 * TILE_H + 4, "", on_edge, k, &l);
        lv_label_set_text(l, k ? "STOP" : "START");
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 8, 4);
        edge_v[k] = ui_text(edge_t[k], &ui_font_bold_16, UI_FG, "");
        lv_obj_align(edge_v[k], LV_ALIGN_BOTTOM_RIGHT, -8, -6);
    }

    l = ui_box(card, 10, LOW_Y, 200, LOW_H);
    ui_panel_style(l, 6, UI_PANEL, UI_PANEL_HI, UI_CYAN);
    width_mode = ui_text(l, &ui_font_semi_12, UI_CYAN, "");
    lv_obj_align(width_mode, LV_ALIGN_TOP_LEFT, 8, 4);
    width_v = ui_text(l, &ui_font_bold_18, UI_FG, "");
    lv_obj_align(width_v, LV_ALIGN_BOTTOM_MID, 0, -8);

    ui_popup_place_return(W - 100, LOW_Y + LOW_H - 36, 90, 36);   /* under FIX */
    full_t = tile_at(card, 218, LOW_Y, 148, LOW_H, "FULL", on_full, 0, &full_l);
    lv_obj_align(full_l, LV_ALIGN_CENTER, 0, 6);
    full_cap = ui_text(full_t, &ui_font_semi_12, UI_DIM, "0 - 32 MHz");
    lv_obj_align(full_cap, LV_ALIGN_TOP_MID, 0, 4);
    show();
}

void ui_span_popup_refresh(const struct ui_span_view *v)
{
    view = *v;
    show();
}

bool ui_span_popup_is_open(void)
{
    return open_;
}

void ui_span_popup_turn(int steps)
{
    if (open_ && steps && cbs.span)
        cbs.span(ui_span_step(view.khz, steps, fine, view.max_khz));
}

void ui_span_popup_push(void)
{
    fine = !fine;
    show();
}

/* ---------------------------------------------------------- the keypad */

#define KX 60
#define KY 30
#define KW 360
#define KH 238

static int kp_which;
static char kp_text[16];
static lv_obj_t *kp_value;

static void kp_show(void)
{
    char b[24];

    lv_snprintf(b, sizeof b, "%s MHz", kp_text[0] ? kp_text : "_");
    lv_label_set_text(kp_value, b);
}

/* "7.0123" MHz to Hz; 0 if it is not a number */
static uint32_t kp_hz(void)
{
    uint32_t mhz = 0, frac = 0, unit = 100000;
    const char *s = kp_text;

    if (!*s)
        return 0;
    for (; *s >= '0' && *s <= '9'; s++)
        mhz = mhz * 10 + (uint32_t)(*s - '0');
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9' && unit; s++, unit /= 10)
            frac += (uint32_t)(*s - '0') * unit;
    return mhz > 4000 ? 0 : mhz * 1000000 + frac;
}

static void kp_closed(void)
{
}

static void on_kp(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    size_t n = 0;

    while (kp_text[n])
        n++;
    if (k == 'E') {                     /* ENT: the edge, and the SPAN popup under it again */
        uint32_t hz = kp_hz();

        if (hz && cbs.edge)
            cbs.edge(kp_which, hz);
        if (kp_which)
            view.hi = hz ? hz : view.hi;
        else
            view.lo = hz ? hz : view.lo;
        ui_popup_close();
        return;
    }
    if (k == '<') {
        if (n)
            kp_text[n - 1] = 0;
    } else if (n < sizeof kp_text - 1 && !(k == '.' && n && kp_text[n - 1] == '.')) {
        kp_text[n] = (char)k;
        kp_text[n + 1] = 0;
    }
    kp_show();
}

static void keypad_open(int which)
{
    static const char keys[12] = { '1', '2', '3', '4', '5', '6', '7', '8', '9', '.', '0', '<' };
    lv_obj_t *card, *l;
    char b[2] = { 0, 0 };

    kp_which = which;
    kp_text[0] = 0;
    card = ui_popup_push(KX, KY, KW, KH, which ? "STOP" : "START", kp_closed);
    kp_value = ui_text(card, &ui_font_bold_18, UI_AMBER, "");
    lv_obj_align(kp_value, LV_ALIGN_TOP_RIGHT, -14, 6);
    for (int i = 0; i < 12; i++) {
        b[0] = keys[i];
        tile_at(card, 12 + i % 3 * 80, 36 + i / 3 * 48, 74, 42, keys[i] == '<' ? "DEL" : b, on_kp,
                keys[i], 0);
    }
    tile_at(card, 252, 36, 90, 3 * 48 - 6, "ENT", on_kp, 'E', &l);
    ui_popup_place_return(252, 36 + 3 * 48, 90, 42);       /* under ENT */
    kp_show();
}
