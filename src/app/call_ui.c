/* Who is calling, and the RX HISTORY pages (call_ui.h). The GUI task's.
 *
 * What a call shows is worked out once (describe()), from the call as an
 * RX HISTORY entry, for the line, the card and both pages alike:
 *
 *   DMR, P25   the IDs; the caller's callsign, name and place from the ID
 *              database when it has them, else the number
 *   NXDN       the IDs (no database: NXDN IDs are the network's own)
 *   YSF, M17   the callsigns sent
 *   D-STAR     MY / its suffix, UR, the repeaters, the slow-data message
 */
#include "FreeRTOS.h"
#include "task.h"
#include "call_log.h"
#include "call_rx.h"
#include "call_ui.h"
#include "dials.h"
#include "ids.h"
#include "keys.h"
#include "layout.h"
#include "popup.h"
#include "settings.h"
#include "softkeys.h"
#include "theme.h"

#define HOLD_MS 5000                    /* a call stays on show this long after it ends */
#define ROWS    7                       /* the history list's rows on a page */
#define CLEAR_MS 3000                   /* CLEAR: a second touch within this clears */

#define ARROW "\xE2\x86\x92"            /* -> */
#define DOT   "\xC2\xB7"                /* the middle dot */

/* ------------------------------------------------------------ what to show */

struct desc {
    char caller[24];                    /* the callsign, or the ID */
    char sub[64];                       /* under it: "ID 3027527"; D-STAR: UR and the repeaters */
    char name[48];                      /* the database's name; D-STAR: "/ 705" */
    char place[112];                    /* city, state, country; D-STAR: the message */
    int place_msg;                      /* place is a message: amber */
    char dst[32];                       /* "TG 46001", "ALL", "-> 1234", "CQCQCQ" */
    char extra[32];                     /* "TS1 . CC1", "NAC 293", "RAN 1", "ENC" */
};

static const char *mode_name(int mode)
{
    switch (mode) {
    case CALL_DSTAR:  return "DV";
    case CALL_DMR:    return "DMR";
    case CALL_YSF:    return "YSF";
    case CALL_P25:    return "P25";
    case CALL_M17:    return "M17";
    case CALL_NXDN48:   return "NXDN-N";
    case CALL_NXDN96:   return "NXDN";
    case CALL_TETRA:    return "TETRA";
    default:            return "?";
    }
}

/* the database's entry for @id: 1 and *in once looked up (asked for, the
 * first time: it comes a little later) */
static int lookup(uint32_t id, struct ids_info *in)
{
    int r = ids_get(id, in);

    if (r < 0)
        ids_want(id);
    return r > 0;
}

/* ", " and @b after what @out holds (either may be empty) */
static void join(char *out, int size, const char *b)
{
    int n = lv_strlen(out);

    if (b[0])
        lv_snprintf(out + n, size - n, "%s%s", n ? ", " : "", b);
}

static void describe(const struct call_entry *e, struct desc *d)
{
    const char (*t)[CALL_TEXT_MAX + 1] = e->text;

    lv_memzero(d, sizeof *d);
    switch (e->mode) {
    case CALL_DMR:
    case CALL_P25:
    case CALL_NXDN48:
    case CALL_NXDN96: {
        struct ids_info in;

        if (!e->have_ids)
            break;
        if (e->src && e->mode != CALL_NXDN48 && e->mode != CALL_NXDN96 && lookup(e->src, &in)) {
            lv_snprintf(d->caller, sizeof d->caller, "%s", in.callsign);
            lv_snprintf(d->sub, sizeof d->sub, "ID %lu", (unsigned long)e->src);
            lv_snprintf(d->name, sizeof d->name, "%s", in.name);
            join(d->place, sizeof d->place, in.city);
            join(d->place, sizeof d->place, in.state);
            join(d->place, sizeof d->place, in.country);
        } else if (e->src) {
            lv_snprintf(d->caller, sizeof d->caller, "%lu", (unsigned long)e->src);
        }
        if (e->flags & CALL_ALL)
            lv_snprintf(d->dst, sizeof d->dst, "ALL");
        else
            lv_snprintf(d->dst, sizeof d->dst, e->flags & CALL_GROUP ? "TG %lu" : ARROW " %lu",
                        (unsigned long)e->dst);
        if (e->mode == CALL_DMR)
            lv_snprintf(d->extra, sizeof d->extra, "TS%d " DOT " CC%d", e->x1, e->x2);
        else if (e->mode == CALL_P25)
            lv_snprintf(d->extra, sizeof d->extra, "NAC %03X", (e->x1 & 0xFF) << 8 | (e->x2 & 0xFF));
        else
            lv_snprintf(d->extra, sizeof d->extra, "RAN %d", e->x1);
        break;
    }
    case CALL_DSTAR:
        lv_snprintf(d->caller, sizeof d->caller, "%s", t[CALL_T_SRC]);
        if (t[CALL_T_SFX][0])
            lv_snprintf(d->name, sizeof d->name, "/ %s", t[CALL_T_SFX]);
        lv_snprintf(d->dst, sizeof d->dst, "%s", t[CALL_T_DST]);
        if (t[CALL_T_DST][0])
            lv_snprintf(d->sub, sizeof d->sub, "UR %s", t[CALL_T_DST]);
        if (t[CALL_T_RPT1][0] && t[CALL_T_RPT1][0] != '*' && t[CALL_T_RPT1][0] != ' ') {
            int n = lv_strlen(d->sub);

            lv_snprintf(d->sub + n, sizeof d->sub - n, "%sRPT1 %s  RPT2 %s", n ? "   " : "",
                        t[CALL_T_RPT1], t[CALL_T_RPT2]);
        }
        if (t[CALL_T_MSG][0]) {
            lv_snprintf(d->place, sizeof d->place, "\"%s\"", t[CALL_T_MSG]);
            d->place_msg = 1;
        }
        break;
    case CALL_TETRA: {
        struct ids_info in;
        int is_dmo = e->have_ids && (e->x1 & 0x80) != 0;
        int cc = e->x1 & 0x3F;
        int ts = e->x2;

        if (e->have_ids && e->src && lookup(e->src, &in)) {
            lv_snprintf(d->caller, sizeof d->caller, "%s", in.callsign);
            if (t[CALL_T_RPT1][0])
                lv_snprintf(d->sub, sizeof d->sub, "SSI %lu  %s", (unsigned long)e->src, t[CALL_T_RPT1]);
            else
                lv_snprintf(d->sub, sizeof d->sub, "SSI %lu", (unsigned long)e->src);
        } else {
            lv_snprintf(d->caller, sizeof d->caller, "%s", t[CALL_T_SRC][0] ? t[CALL_T_SRC] : "TETRA");
            if (t[CALL_T_RPT1][0])
                lv_snprintf(d->sub, sizeof d->sub, "%s", t[CALL_T_RPT1]);
        }
        if (t[CALL_T_ALIAS][0])
            lv_snprintf(d->name, sizeof d->name, "%s", t[CALL_T_ALIAS]);
        if (e->have_ids && e->dst)
            lv_snprintf(d->dst, sizeof d->dst, e->flags & CALL_GROUP ? "TG %lu" : ARROW " %lu",
                        (unsigned long)e->dst);
        if (e->have_ids) {
            if (is_dmo)
                lv_snprintf(d->extra, sizeof d->extra, "DMO");
            else if (ts >= 1 && ts <= 4)
                lv_snprintf(d->extra, sizeof d->extra, "TS%d " DOT " CC%d", ts, cc);
            else
                lv_snprintf(d->extra, sizeof d->extra, "TMO " DOT " CC%d", cc);
        }
        if (t[CALL_T_MSG][0]) {
            lv_snprintf(d->place, sizeof d->place, "%s", t[CALL_T_MSG]);
            d->place_msg = (t[CALL_T_SFX][0] == '1');
        }
        break;
    }
    default: {                          /* YSF, M17: the callsigns */
        const char *s = t[CALL_T_DST];

        while (*s == '*')
            s++;
        lv_snprintf(d->caller, sizeof d->caller, "%s", t[CALL_T_SRC]);
        /* YSF's "**********" is everyone, as M17's "ALL" */
        lv_snprintf(d->dst, sizeof d->dst, "%s", t[CALL_T_DST][0] && !*s ? "ALL" : t[CALL_T_DST]);
        break;
    }
    }
    if (e->flags & CALL_CRYPT) {
        int n = lv_strlen(d->extra);

        lv_snprintf(d->extra + n, sizeof d->extra - n, "%sENC", n ? "  " : "");
    }
}

/* "0:12", "12:05", "1:02:03" */
static void duration(char *out, int size, uint32_t s)
{
    if (s >= 3600)
        lv_snprintf(out, size, "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
                    (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else
        lv_snprintf(out, size, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* how long ago an entry was heard: "now", "12m", "3h05"; "-" for one of
 * an earlier start (no clock yet) */
static void ago(char *out, int size, const struct call_entry *e)
{
    struct settings s;
    uint32_t a;

    settings_get(&s);
    if (e->start != s.starts) {
        lv_snprintf(out, size, "-");
        return;
    }
    a = now_ms() / 1000 - e->at_s;
    if (a < 60)
        lv_snprintf(out, size, "now");
    else if (a < 3600)
        lv_snprintf(out, size, "%lum", (unsigned long)(a / 60));
    else
        lv_snprintf(out, size, "%luh%02lu", (unsigned long)(a / 3600), (unsigned long)(a / 60 % 60));
}

/* "S7", "S9+20" */
static void s_units(char *out, int size, int db)
{
    if (db <= -128)
        lv_snprintf(out, size, "-");
    else if (db >= 0)
        lv_snprintf(out, size, db ? "S9+%d" : "S9", db);
    else
        lv_snprintf(out, size, "S%d", db <= -54 ? 0 : 9 + (db - 5) / 6);
}

/* a label's text, only if it changed (a new text redraws) */
static void set(lv_obj_t *l, const char *text)
{
    if (l && lv_strcmp(lv_label_get_text(l), text))
        lv_label_set_text(l, text);
}

static void set_colour(lv_obj_t *l, uint32_t rgb)
{
    lv_obj_set_style_text_color(l, ui_c(rgb), 0);
}

static void show(lv_obj_t *o, int on)
{
    if (!o)
        return;
    if (on)
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

/* @l one line @w wide, cut with "..." (LVGL wraps a label without a height) */
static void one_line(lv_obj_t *l, int w)
{
    lv_obj_set_size(l, w, lv_font_get_line_height(lv_obj_get_style_text_font(l, 0)));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
}

static void on_call_tap(lv_event_t *e)
{
    (void)e;
    call_ui_history_open();
}

/* ------------------------------------------------------------ the line and the card */

static struct {
    lv_obj_t *box, *caller, *name, *dst, *time, *mode;
} line;

static struct {
    lv_obj_t *box, *caller, *sub, *name, *place, *dst, *time, *extra, *rx;
} card;

void call_ui_attach(lv_obj_t *screen)
{
    lv_obj_t *sc = ui_layout_find("scope"), *row, *o;
    int bottom = 239;                   /* 2 px above the soft keys (y = 241) */

    lv_memzero(&line, sizeof line);
    lv_memzero(&card, sizeof card);
    if (sc) {
        lv_area_t a;

        lv_obj_update_layout(sc);
        lv_obj_get_coords(sc, &a);
        if (a.y2 > 140)
            bottom = a.y2 + 1;
    }

    /* LINE: full-width strip anchored at the bottom of the scope (never
     * covers the frequency or S-meter, keeps the upper spectrum visible) */
    {
        int w = LV_HOR_RES - 6;

        o = line.box = ui_box(screen, 3, bottom - 27, w, 27);
        ui_panel_style(o, 6, UI_PANEL, UI_PANEL_HI, 0x2E6E86);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(o, on_call_tap, LV_EVENT_CLICKED, 0);
        row = ui_box(o, 8, 0, w - 8 - 58, 27);     /* the mode at the right end */
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 8, 0);
        line.caller = ui_text(row, &ui_font_bold_16, UI_FG, "");
        line.name = ui_text(row, &ui_font_semi_14, UI_FG, "");
        line.dst = ui_text(row, &ui_font_semi_14, UI_CYAN, "");
        line.time = ui_text(row, &ui_font_semi_14, UI_GREEN, "");
        line.mode = ui_text(o, &ui_font_semi_12, UI_DIM, "");
        lv_obj_align(line.mode, LV_ALIGN_RIGHT_MID, -8, 0);
        show(o, 0);
    }

    /* CARD: enlarged 92 px tall x 474 px wide panel anchored at the bottom of
     * the scope (y = 147..239), never overlapping the frequency or S-meter */
    {
        int w = LV_HOR_RES - 6;

        o = card.box = ui_box(screen, 3, bottom - 92, w, 92);
        ui_panel_style(o, 8, UI_PANEL, UI_PANEL_HI, 0x2E6E86);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(o, on_call_tap, LV_EVENT_CLICKED, 0);
        /* Row 1: caller (big), name/network (middle), destination/TG (right) */
        card.caller = ui_text(o, &ui_font_bold_28, UI_FG, "");
        lv_obj_set_pos(card.caller, 12, 4);
        card.name = ui_text(o, &ui_font_bold_16, UI_FG, "");
        lv_obj_set_pos(card.name, 172, 10);
        card.dst = ui_text(o, &ui_font_bold_16, UI_CYAN, "");
        lv_obj_align(card.dst, LV_ALIGN_TOP_RIGHT, -12, 8);
        /* Row 2: RF/cell/repeater info (left), TS / CC / ENC (right) */
        card.sub = ui_text(o, &ui_font_semi_14, UI_DIM, "");
        lv_obj_set_pos(card.sub, 12, 39);
        card.extra = ui_text(o, &ui_font_semi_14, UI_DIM, "");
        lv_obj_align(card.extra, LV_ALIGN_TOP_RIGHT, -12, 39);
        /* Row 3: full-width message / SDS / GPS / place (left), duration & RX (right) */
        card.place = ui_text(o, &ui_font_semi_14, UI_DIM, "");
        lv_obj_set_pos(card.place, 12, 64);
        one_line(card.place, w - 110);
        card.time = ui_text(o, &ui_font_semi_14, UI_GREEN, "");
        lv_obj_align(card.time, LV_ALIGN_BOTTOM_RIGHT, -46, -8);
        card.rx = ui_text(o, &ui_font_bold_16, UI_GREEN, "RX");
        lv_obj_align(card.rx, LV_ALIGN_BOTTOM_RIGHT, -12, -7);
        show(o, 0);
    }
}

static void update_line(const struct call_entry *e, const struct desc *d, const char *t)
{
    set(line.caller, d->caller);
    set(line.name, d->place_msg ? d->place : d->name);
    set_colour(line.name, d->place_msg ? UI_AMBER : UI_FG);
    set(line.dst, d->dst[0] ? d->dst : "");
    set(line.time, t);
    set(line.mode, mode_name(e->mode));
}

static void update_card(const struct call_entry *e, const struct desc *d, const char *t, int active)
{
    int w = LV_HOR_RES - 6;

    set(card.caller, d->caller);
    set(card.sub, d->sub);
    set(card.name, d->name);
    set(card.place, d->place);
    set_colour(card.place, d->place_msg ? UI_AMBER : UI_DIM);
    set(card.dst, e->mode == CALL_DSTAR ? "" : d->dst);         /* D-STAR: UR is in sub */
    set(card.extra, d->extra);
    set(card.time, t);
    show(card.rx, active);

    /* Keep Row 1 (caller / name / dst) and Row 2 (sub / extra) from overlapping */
    lv_obj_update_layout(card.caller);
    lv_obj_update_layout(card.dst);
    {
        int nx = 12 + lv_obj_get_width(card.caller) + 12;
        int dw = lv_obj_get_width(card.dst);
        int right = w - 12 - dw - (dw ? 12 : 0);
        int nw = right - nx;

        if (nw >= 36) {
            lv_obj_set_x(card.name, nx);
            one_line(card.name, nw);
            show(card.name, 1);
        } else {
            show(card.name, 0);
        }
    }
    lv_obj_update_layout(card.extra);
    {
        int ew = lv_obj_get_width(card.extra);
        int sw = w - 24 - ew - (ew ? 12 : 0);

        one_line(card.sub, sw > 60 ? sw : 60);
    }
    one_line(card.place, w - (active ? 108 : 74));
}

/* ------------------------------------------------------------ settings */

int call_ui_show(void)
{
    struct settings s;

    settings_get(&s);
    return s.call_show < CALL_SHOW_N ? s.call_show : CALL_SHOW_OFF;
}

void call_ui_set_show(int v)
{
    struct settings s;

    settings_get(&s);
    s.call_show = (uint8_t)v;
    settings_set(&s);
}

const char *call_ui_show_name(int v)
{
    static const char *const names[CALL_SHOW_N] = { "OFF", "LINE", "CARD" };

    return v >= 0 && v < CALL_SHOW_N ? names[v] : "?";
}

/* ------------------------------------------------------------ the history pages */

static struct {
    lv_obj_t *root;                     /* the page open, 0 when none */
    int detail;                         /* the details page, else the list */
    int sel, top;                       /* the list: the entry chosen, the first shown */
    TickType_t clear_at;                /* CLEAR touched once, then (0: not) */
    int want;                           /* the page to go to: W_* (W_STAY: none) */
    lv_obj_t *title, *count, *keys;
    struct {
        lv_obj_t *box, *ago, *mode, *caller, *name, *dst, *len;
    } row[ROWS];
    /* the details page */
    lv_obj_t *caller, *name, *place, *k[7], *v[7];
} pg;

static void page_close(void)
{
    if (pg.root)
        lv_obj_delete(pg.root);
    pg.root = 0;
}

static void page_build(int detail);

/* Going to another page waits for the next update: a touch's handler must
 * not delete the key or row it runs for (LVGL is still using it). */
enum { W_STAY, W_LIST, W_DETAIL, W_CLOSE };

static void go(int where)
{
    pg.want = where;
}

static void list_move(int by)
{
    int n = call_log_count();

    pg.sel += by;
    if (pg.sel >= n)
        pg.sel = n - 1;
    if (pg.sel < 0)
        pg.sel = 0;
    if (pg.sel < pg.top)
        pg.top = pg.sel;
    if (pg.sel >= pg.top + ROWS)
        pg.top = pg.sel - ROWS + 1;
}

static void on_key(int i)
{
    if (pg.detail) {                    /* <  >  ...  BACK */
        if (i == 0)
            list_move(-1);
        else if (i == 1)
            list_move(1);
        else if (i == 5)
            go(W_LIST);
        return;
    }
    switch (i) {                        /* up  down  DETAIL  CLEAR  -  BACK */
    case 0: list_move(-1); break;
    case 1: list_move(1); break;
    case 2:
        if (call_log_count())
            go(W_DETAIL);
        break;
    case 3:
        if (pg.clear_at && xTaskGetTickCount() - pg.clear_at < pdMS_TO_TICKS(CLEAR_MS)) {
            call_log_clear();
            pg.sel = pg.top = 0;
            pg.clear_at = 0;
        } else {
            pg.clear_at = xTaskGetTickCount();  /* a second touch clears */
        }
        break;
    case 5: go(W_CLOSE); break;
    default: break;
    }
}

static void on_row(lv_event_t *e)
{
    int i = pg.top + (int)(intptr_t)lv_event_get_user_data(e);

    if (i >= call_log_count())
        return;
    if (i == pg.sel)
        go(W_DETAIL);                   /* a second touch: its details */
    else
        pg.sel = i;
}

/* the page's frame: everything under the status bar, a title bar, the
 * soft keys */
static lv_obj_t *frame(void)
{
    lv_obj_t *root = ui_box(lv_layer_top(), 0, 0, LV_HOR_RES, LV_VER_RES), *body, *bar;

    body = ui_box(root, 0, 23, LV_HOR_RES, LV_VER_RES - 23);
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(body, ui_c(UI_BG0), 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_CLICKABLE);       /* touches stop here */
    bar = ui_box(root, 0, 23, LV_HOR_RES, 22);
    ui_panel_style(bar, 0, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    pg.title = ui_text(bar, &ui_font_bold_16, UI_FG, "RX HISTORY");
    lv_obj_align(pg.title, LV_ALIGN_CENTER, 0, 0);
    pg.count = ui_text(bar, &ui_font_semi_12, UI_DIM, "");
    lv_obj_align(pg.count, LV_ALIGN_RIGHT_MID, -10, 0);
    pg.keys = ui_softkeys_create(root, 6, on_key);
    return root;
}

static lv_obj_t *cell(lv_obj_t *parent, const lv_font_t *font, uint32_t rgb, int x, int w)
{
    lv_obj_t *l = ui_text(parent, font, rgb, "");

    one_line(l, w);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, x, 0);
    return l;
}

/* the columns: x and width */
enum { C_AGO = 6, C_MODE = 44, C_CALLER = 110, C_NAME = 220, C_DST = 352, C_LEN = 436 };

static void page_build(int detail)
{
    lv_obj_t *l;

    page_close();
    lv_memzero(&pg.row, sizeof pg.row);
    pg.root = frame();
    pg.detail = detail;
    pg.want = W_STAY;
    pg.clear_at = 0;
    if (!detail) {
        static const struct { const char *name; int x; } heads[] = {
            { "AGO", C_AGO }, { "MODE", C_MODE }, { "CALLER", C_CALLER },
            { "NAME / MESSAGE", C_NAME }, { "TO", C_DST }, { "LEN", C_LEN },
        };

        for (unsigned i = 0; i < sizeof heads / sizeof heads[0]; i++) {
            l = ui_text(pg.root, &ui_font_semi_12, UI_DIM, heads[i].name);
            lv_obj_set_pos(l, heads[i].x, 48);
        }
        for (int r = 0; r < ROWS; r++) {
            lv_obj_t *b = ui_box(pg.root, 0, 64 + r * 24, LV_HOR_RES, 24);

            lv_obj_set_style_bg_color(b, ui_c(0x1C3A5A), 0);
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(b, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)r);
            pg.row[r].box = b;
            pg.row[r].ago = cell(b, &ui_font_semi_14, UI_DIM, C_AGO, C_MODE - C_AGO - 4);
            pg.row[r].mode = cell(b, &ui_font_semi_14, UI_CYAN, C_MODE, C_CALLER - C_MODE - 4);
            pg.row[r].caller = cell(b, &ui_font_bold_16, UI_FG, C_CALLER, C_NAME - C_CALLER - 4);
            pg.row[r].name = cell(b, &ui_font_semi_14, UI_FG, C_NAME, C_DST - C_NAME - 6);
            pg.row[r].dst = cell(b, &ui_font_semi_14, UI_FG, C_DST, C_LEN - C_DST - 4);
            pg.row[r].len = cell(b, &ui_font_semi_14, UI_DIM, C_LEN, LV_HOR_RES - C_LEN - 4);
        }
        ui_softkeys_set(pg.keys, 0, "\xE2\x96\xB2", 0, false);    /* up */
        ui_softkeys_set(pg.keys, 1, "\xE2\x96\xBC", 0, false);    /* down */
        ui_softkeys_font(pg.keys, 0, &ui_font_bold_28);
        ui_softkeys_font(pg.keys, 1, &ui_font_bold_28);
        ui_softkeys_set(pg.keys, 2, "DETAIL", 0, false);
        ui_softkeys_set(pg.keys, 3, "CLEAR", 0, false);
        ui_softkeys_set(pg.keys, 4, "", 0, false);
        ui_softkeys_enable(pg.keys, 4, false);
        ui_softkeys_return(pg.keys, 5);       /* BACK */
    } else {
        pg.caller = ui_text(pg.root, &ui_font_bold_28, UI_FG, "");
        lv_obj_set_pos(pg.caller, 12, 52);
        pg.name = ui_text(pg.root, &ui_font_bold_16, UI_FG, "");
        lv_obj_set_pos(pg.name, 200, 54);
        pg.place = ui_text(pg.root, &ui_font_semi_12, UI_DIM, "");
        lv_obj_set_pos(pg.place, 200, 76);
        one_line(pg.place, LV_HOR_RES - 210);
        for (int i = 0; i < 7; i++) {
            pg.k[i] = ui_text(pg.root, &ui_font_semi_14, UI_DIM, "");
            lv_obj_set_pos(pg.k[i], 12, 96 + i * 19);
            pg.v[i] = ui_text(pg.root, &ui_font_semi_14, UI_FG, "");
            lv_obj_set_pos(pg.v[i], 92, 96 + i * 19);
            one_line(pg.v[i], LV_HOR_RES - 104);
        }
        ui_softkeys_set(pg.keys, 0, "\xE2\x97\x80", 0, false);    /* the newer */
        ui_softkeys_set(pg.keys, 1, "\xE2\x96\xB6", 0, false);    /* the older */
        ui_softkeys_font(pg.keys, 0, &ui_font_bold_28);
        ui_softkeys_font(pg.keys, 1, &ui_font_bold_28);
        for (int i = 2; i < 5; i++) {
            ui_softkeys_set(pg.keys, i, "", 0, false);
            ui_softkeys_enable(pg.keys, i, false);
        }
        ui_softkeys_return(pg.keys, 5);       /* BACK */
    }
}

static void list_update(void)
{
    char text[32];
    int n = call_log_count();

    if (pg.sel >= n)
        pg.sel = n ? n - 1 : 0;
    if (pg.top > pg.sel)
        pg.top = pg.sel;
    lv_snprintf(text, sizeof text, n ? "%d / %d" : "none", pg.sel + 1, n);
    set(pg.count, text);
    for (int r = 0; r < ROWS; r++) {
        struct call_entry e;
        struct desc d;
        int i = pg.top + r;

        if (!call_log_get(i, &e)) {
            show(pg.row[r].box, 0);
            continue;
        }
        show(pg.row[r].box, 1);
        describe(&e, &d);
        lv_obj_set_style_bg_opa(pg.row[r].box, i == pg.sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        ago(text, sizeof text, &e);
        set(pg.row[r].ago, text);
        set(pg.row[r].mode, mode_name(e.mode));
        set(pg.row[r].caller, d.caller[0] ? d.caller : "?");
        set(pg.row[r].name, d.place_msg ? d.place : d.name);
        set_colour(pg.row[r].name, d.place_msg ? UI_AMBER : UI_FG);
        set(pg.row[r].dst, d.dst);
        duration(text, sizeof text, e.len_s);
        set(pg.row[r].len, text);
    }
    {
        int armed = pg.clear_at && xTaskGetTickCount() - pg.clear_at < pdMS_TO_TICKS(CLEAR_MS);

        ui_softkeys_set(pg.keys, 3, armed ? "CLEAR?" : "CLEAR", 0, armed);
    }
}

static void detail_update(void)
{
    struct call_entry e;
    struct desc d;
    char text[64], t2[16];
    int k = 0;

    if (!call_log_get(pg.sel, &e)) {
        go(W_LIST);                     /* cleared meanwhile */
        return;
    }
    describe(&e, &d);
    lv_snprintf(text, sizeof text, "RX HISTORY  %d / %d", pg.sel + 1, call_log_count());
    set(pg.title, text);
    set(pg.caller, d.caller[0] ? d.caller : "?");
    set(pg.name, d.name);
    set(pg.place, d.place_msg ? "" : d.place);
    lv_obj_update_layout(pg.caller);
    {
        int x = 12 + lv_obj_get_width(pg.caller) + 16;

        lv_obj_set_x(pg.name, x < 200 ? 200 : x);
        lv_obj_set_x(pg.place, x < 200 ? 200 : x);
    }
#define ROW(key, ...) do { if (k < 7) { set(pg.k[k], key); \
        lv_snprintf(text, sizeof text, __VA_ARGS__); set(pg.v[k], text); k++; } } while (0)
    ROW("Mode", "%s%s%s", mode_name(e.mode), d.extra[0] ? "   " : "", d.extra);
    if (e.have_ids)
        ROW("ID", "%lu", (unsigned long)e.src);
    if (e.mode == CALL_DSTAR) {
        ROW("To", "%s", e.text[CALL_T_DST]);
        if (e.text[CALL_T_RPT1][0])
            ROW("Via", "%s  %s", e.text[CALL_T_RPT1], e.text[CALL_T_RPT2]);
        if (e.text[CALL_T_MSG][0])
            ROW("Message", "%s", e.text[CALL_T_MSG]);
    } else {
        ROW("To", "%s%s", d.dst, !e.have_ids ? "" : e.flags & CALL_ALL ? "  (all)" :
                                 e.flags & CALL_GROUP ? "  (group)" : "  (private)");
    }
    ROW("Freq", "%lu.%06lu MHz", (unsigned long)(e.hz / 1000000), (unsigned long)(e.hz % 1000000));
    ago(t2, sizeof t2, &e);
    duration(text, sizeof text, e.len_s);
    {
        char len[16];

        lv_snprintf(len, sizeof len, "%s", text);
        ROW("Time", "%s%s   lasted %s", t2, t2[0] == '-' || !lv_strcmp(t2, "now") ? "" : " ago", len);
    }
    s_units(t2, sizeof t2, e.sig_db);
    ROW("Signal", "%s", t2);
#undef ROW
    for (; k < 7; k++) {
        set(pg.k[k], "");
        set(pg.v[k], "");
    }
}

/* at the next update (the FUNC popup's tile asks from its own touch) */
void call_ui_history_open(void)
{
    pg.want = W_LIST;
    pg.sel = pg.top = 0;
}

int call_ui_input(const struct input_event *e)
{
    if (!pg.root)
        return 0;
    if (e->type == INPUT_DIAL && e->id == DIAL_MAIN) {
        static int counts;              /* a step a detent (4 counts) */

        counts += e->value;
        if (counts / 4)
            list_move(counts / 4);
        counts %= 4;
        return 1;
    }
    if (e->type == INPUT_KEY && e->id == KEY_EXIT) {
        if (e->value)
            go(pg.detail ? W_LIST : W_CLOSE);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------ the update */

void call_ui_update(uint32_t hz, int dv, int sig_db)
{
    static struct call c;
    static uint32_t peak_of;            /* the call the peak is of (its start), */
    static int peak = -128;             /* the strongest signal in it */
    struct call ended;
    struct call_entry e;
    struct desc d;
    char t[16];
    int on, mode = call_ui_show();
    uint32_t now = now_ms();

    call_rx_get(&c);                    /* 0: it was changing; the last copy stands */
    if (c.active) {
        if (peak_of != c.start_ms) {
            peak_of = c.start_ms;
            peak = -128;
        }
        if (sig_db > peak)
            peak = sig_db;
    }
    /* every call that ended goes to the history, shown or not */
    while (call_rx_ended(&ended)) {
        if (!ended.have_ids && !ended.text[CALL_T_SRC][0])
            continue;                   /* nothing decoded of it: nothing to keep */
        call_log_make(&ended, hz, ended.start_ms == peak_of ? peak : -128, &e);
        call_log_add(&e);
    }

    on = dv && mode != CALL_SHOW_OFF && (c.have_ids || c.text[CALL_T_SRC][0]) &&
         (c.active || now - c.last_ms < HOLD_MS);
    if (on) {
        call_log_make(&c, hz, peak, &e);
        describe(&e, &d);
        duration(t, sizeof t, ((c.active ? now : c.last_ms) - c.start_ms) / 1000);
        if (mode == CALL_SHOW_LINE && line.box)
            update_line(&e, &d, t);
        if (mode == CALL_SHOW_CARD && card.box)
            update_card(&e, &d, t, c.active);
    }
    show(line.box, on && mode == CALL_SHOW_LINE);
    show(card.box, on && mode == CALL_SHOW_CARD);

    if (pg.want != W_STAY) {            /* a page asked for by a touch or key */
        if (!pg.root && ui_popup_is_open())
            ui_popup_close();           /* opened from the FUNC popup */
        if (pg.want == W_CLOSE)
            page_close();
        else
            page_build(pg.want == W_DETAIL);
        pg.want = W_STAY;
    }
    if (pg.root) {                      /* a history page: as the list is now */
        if (pg.detail)
            detail_update();
        else
            list_update();
    }
}
