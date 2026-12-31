/* Option 1 FT8 / FT4 VFO Panel (y = 86..272) in French, faithful to reference UI.
 * All widgets use Open705 native ui_box() and ui_text() (zero LVGL theme padding). */
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "lib.h"
#include "radio.h"
#include "theme.h"
#include "menu_ui.h"
#include "../modes/ft8.h"
#include "../modes/ft_dxcc.h"
#include "ft8_panel.h"

#define PANEL_Y    86
#define PANEL_H    186
#define TABLE_W    406
#define RAIL_X     408
#define RAIL_W     72
#define LIST_ROWS  10

enum {
    PAGE_LIST = 0,
    PAGE_MENU,
    PAGE_QSO,
    PAGE_SETUP,
    PAGE_AUTO,
    PAGE_TIME,
    PAGE_LOG,
    PAGE_KBD
};

static const struct {
    const char *label;
    uint32_t ft8_hz;
    uint32_t ft4_hz;
} ft_bands[] = {
    { "80m",   3573000u,  3575500u },
    { "40m",   7074000u,  7047500u },
    { "30m",  10136000u, 10140000u },
    { "20m",  14074000u, 14080000u },
    { "17m",  18100000u, 18104000u },
    { "15m",  21074000u, 21140000u },
    { "12m",  24915000u, 24919000u },
    { "10m",  28074000u, 28180000u },
    { "6m",   50313000u, 50318000u },
};
#define N_FT_BANDS ((int)(sizeof(ft_bands) / sizeof(ft_bands[0])))

static struct {
    lv_obj_t *panel;

    /* Page containers */
    lv_obj_t *pg_list, *pg_menu, *pg_qso, *pg_setup, *pg_auto, *pg_time, *pg_log, *pg_kbd;
    int       page;

    /* PAGE_LIST widgets */
    lv_obj_t *prog_fill;
    lv_obj_t *hdr_bar, *hdr_status;
    lv_obj_t *row_box[LIST_ROWS];
    lv_obj_t *row_sep[LIST_ROWS];
    lv_obj_t *row_slot[LIST_ROWS];
    lv_obj_t *row_flag[LIST_ROWS];
    lv_obj_t *row_msg[LIST_ROWS];
    lv_obj_t *row_pays[LIST_ROWS];
    lv_obj_t *row_db[LIST_ROWS];
    lv_obj_t *row_hz[LIST_ROWS];
    lv_obj_t *row_km[LIST_ROWS];
    lv_obj_t *row_tick[LIST_ROWS];
    lv_image_dsc_t flag_dsc[LIST_ROWS];
    uint16_t flag_px[LIST_ROWS][FT_FLAG_W * FT_FLAG_H];

    lv_obj_t *call_btn, *call_ico, *call_lbl;
    lv_obj_t *st_auto, *st_mode, *st_timer, *st_sub;
    lv_obj_t *btn_a, *bar_a, *btn_b, *bar_b;

    /* PAGE_MENU widgets */
    lv_obj_t *m_cq_lbl;

    /* PAGE_QSO widgets */
    lv_obj_t *qso_target, *qso_rx, *qso_tx, *qso_send_lbl;
    lv_obj_t *qso_st_btn[6];

    /* PAGE_SETUP widgets */
    lv_obj_t *set_call_lbl, *set_grid_lbl, *set_proto_lbl, *set_tone_lbl, *set_flw_lbl, *set_band_lbl;

    /* PAGE_AUTO widgets */
    lv_obj_t *aut_mode_btn[3], *aut_sort_btn[4], *aut_tries_lbl;

    /* PAGE_TIME widgets */
    lv_obj_t *tim_src_lbl, *tim_utc_lbl;

    /* PAGE_LOG widgets */
    lv_obj_t *log_hdr, *log_row[7];
    int       log_scroll;

    /* PAGE_KBD widgets */
    lv_obj_t *kbd_title, *kbd_val;
    int       kbd_is_grid;
    char      kbd_buf[16];

    /* List state */
    struct ft8_rx_row rows[FT8_MAX_MSGS];
    int       row_n;
    int       scroll;
    int       sel_idx;      /* index in rows[], or -1 */
    int       band_idx;
} p;

static lv_obj_t *make_btn(lv_obj_t *parent, int x, int y, int w, int h,
                          const char *text, const lv_font_t *font,
                          uint32_t bg, uint32_t edge, uint32_t fg,
                          lv_event_cb_t cb, intptr_t tag, lv_obj_t **lbl_out)
{
    lv_obj_t *b = ui_box(parent, x, y, w, h);
    ui_panel_style(b, 4, bg, bg, edge);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    if (cb)
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)tag);
    lv_obj_t *l = ui_text(b, font, fg, text);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}

static void show_page(int pg)
{
    p.page = pg;
    lv_obj_t *all[] = { p.pg_list, p.pg_menu, p.pg_qso, p.pg_setup, p.pg_auto, p.pg_time, p.pg_log, p.pg_kbd };
    for (int i = 0; i < 8; i++) {
        if (!all[i]) continue;
        if (i == pg) lv_obj_remove_flag(all[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(all[i], LV_OBJ_FLAG_HIDDEN);
    }
    ft8_panel_sync();
}

/* ---- Callbacks ---- */
static void on_row_tap(lv_event_t *e)
{
    int vis = (int)(intptr_t)lv_event_get_user_data(e);
    int idx = p.scroll + vis;
    if (idx >= 0 && idx < p.row_n) {
        p.sel_idx = idx;
        ft8_select_row(idx);
        ft8_panel_sync();
    }
}

static void on_rail_call(lv_event_t *e)
{
    (void)e;
    struct ft8_state_snap st;
    ft8_get_state(&st);
    if (st.tx_armed || st.transmitting) {
        ft8_stop();
        p.sel_idx = -1;
    } else {
        ft8_call_or_stop(p.sel_idx);
    }
    ft8_panel_sync();
}

static void on_rail_status(lv_event_t *e)
{
    (void)e;
    show_page(PAGE_QSO);
}

static void on_slot_ab(lv_event_t *e)
{
    int par = (int)(intptr_t)lv_event_get_user_data(e);
    ft8_set_slot_parity(par);
    ft8_panel_sync();
}

static void on_open_menu(lv_event_t *e)
{
    (void)e;
    show_page(PAGE_MENU);
}

enum {
    M_QSO = 1, M_SETUP, M_AUTO, M_TIME, M_LOG, M_CQONLY, M_CLEAR, M_QUIT, M_BACK_LIST
};

static void on_menu_act(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);
    struct ft8_state_snap st;
    ft8_get_state(&st);

    switch (act) {
    case M_QSO:       show_page(PAGE_QSO); break;
    case M_SETUP:     show_page(PAGE_SETUP); break;
    case M_AUTO:      show_page(PAGE_AUTO); break;
    case M_TIME:      show_page(PAGE_TIME); break;
    case M_LOG:       p.log_scroll = 0; show_page(PAGE_LOG); break;
    case M_CQONLY:
        ft8_set_cq_only(!st.cq_only);
        p.scroll = 0;
        p.sel_idx = -1;
        ft8_panel_sync();
        break;
    case M_CLEAR:
        ft8_clear_list();
        p.scroll = 0;
        p.sel_idx = -1;
        show_page(PAGE_LIST);
        break;
    case M_QUIT:
        ft8_panel_close();
        break;
    case M_BACK_LIST:
        show_page(PAGE_LIST);
        break;
    }
}

static void on_qso_stage(lv_event_t *e)
{
    int stg = (int)(intptr_t)lv_event_get_user_data(e);
    ft8_set_stage(stg);
    ft8_panel_sync();
}

static void open_kbd(int is_grid)
{
    struct ft8_state_snap st;
    ft8_get_state(&st);
    p.kbd_is_grid = is_grid;
    format(p.kbd_buf, sizeof(p.kbd_buf), "%s", is_grid ? st.my_grid : st.my_call);
    lv_label_set_text(p.kbd_title, is_grid ? "SAISIR LOCATOR (ex: JN18)" : "SAISIR INDICATIF (ex: F4JGF)");
    lv_label_set_text(p.kbd_val, p.kbd_buf);
    show_page(PAGE_KBD);
}

enum {
    S_CALL = 1, S_GRID, S_PROTO, S_TONE_M, S_TONE_P, S_FOLLOW, S_BAND
};

static void on_setup_act(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);
    struct ft8_state_snap st;
    ft8_get_state(&st);

    switch (act) {
    case S_CALL: open_kbd(0); return;
    case S_GRID: open_kbd(1); return;
    case S_PROTO: {
        int nf = !st.is_ft4;
        ft8_set_protocol(nf);
        radio_request(nf ? ft_bands[p.band_idx].ft4_hz : ft_bands[p.band_idx].ft8_hz, RADIO_USB);
        break;
    }
    case S_TONE_M:
        ft8_set_tx_hz((uint16_t)(st.tx_hz >= 250 ? st.tx_hz - 50 : 200));
        break;
    case S_TONE_P:
        ft8_set_tx_hz((uint16_t)(st.tx_hz <= 2750 ? st.tx_hz + 50 : 2800));
        break;
    case S_FOLLOW:
        ft8_set_follow_hz(!st.follow_rx_hz);
        break;
    case S_BAND:
        p.band_idx = (p.band_idx + 1) % N_FT_BANDS;
        radio_request(st.is_ft4 ? ft_bands[p.band_idx].ft4_hz : ft_bands[p.band_idx].ft8_hz, RADIO_USB);
        break;
    }
    ft8_panel_sync();
}

static void on_auto_mode(lv_event_t *e)
{
    ft8_set_auto_mode((int)(intptr_t)lv_event_get_user_data(e));
    ft8_panel_sync();
}

static void on_auto_sort(lv_event_t *e)
{
    ft8_set_sort_order((int)(intptr_t)lv_event_get_user_data(e));
    ft8_panel_sync();
}

static void on_auto_tries(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    struct ft8_state_snap st;
    ft8_get_state(&st);
    ft8_set_max_tries((int)st.max_tries + d);
    ft8_panel_sync();
}

enum { T_SRC = 1, T_HP, T_MM, T_MP, T_ZERO };

static void on_time_act(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);
    struct ft8_state_snap st;
    ft8_get_state(&st);

    switch (act) {
    case T_SRC:  ft8_set_clock_gps(!st.use_gps_time); break;
    case T_HP:   ft8_set_clock_gps(0); ft8_set_manual_utc((st.utc_hh + 1) % 24, st.utc_mm, st.utc_ss); break;
    case T_MM:   ft8_set_clock_gps(0); ft8_set_manual_utc(st.utc_hh, (st.utc_mm + 59) % 60, st.utc_ss); break;
    case T_MP:   ft8_set_clock_gps(0); ft8_set_manual_utc(st.utc_hh, (st.utc_mm + 1) % 60, st.utc_ss); break;
    case T_ZERO: ft8_set_clock_gps(0); ft8_set_manual_utc(st.utc_hh, st.utc_mm, 0); break;
    }
    ft8_panel_sync();
}

static void on_log_scroll(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    p.log_scroll += d;
    if (p.log_scroll < 0) p.log_scroll = 0;
    ft8_panel_sync();
}

static void on_kbd_key(lv_event_t *e)
{
    int ch = (int)(intptr_t)lv_event_get_user_data(e);
    int len = (int)strlen(p.kbd_buf);
    int max_len = p.kbd_is_grid ? 6 : 12;

    if (ch == -1) { /* DEL */
        if (len > 0) p.kbd_buf[len - 1] = 0;
    } else if (ch == -2) { /* OK */
        struct ft8_state_snap st;
        ft8_get_state(&st);
        if (p.kbd_is_grid) ft8_set_station(st.my_call, p.kbd_buf);
        else ft8_set_station(p.kbd_buf, st.my_grid);
        show_page(PAGE_SETUP);
        return;
    } else if (ch == -3) { /* CANCEL */
        show_page(PAGE_SETUP);
        return;
    } else if (len < max_len) {
        p.kbd_buf[len] = (char)ch;
        p.kbd_buf[len + 1] = 0;
    }
    lv_label_set_text(p.kbd_val, p.kbd_buf);
}

/* ---- Build pages ---- */
static void build_list_page(void)
{
    p.pg_list = ui_box(p.panel, 0, 0, 480, PANEL_H);

    /* Left table container */
    lv_obj_t *tbl = ui_box(p.pg_list, 0, 0, TABLE_W, PANEL_H);
    lv_obj_set_style_bg_color(tbl, ui_c(0x060A0F), 0);
    lv_obj_set_style_bg_opa(tbl, LV_OPA_COVER, 0);

    /* 2px top progress bar */
    lv_obj_t *ptrack = ui_box(tbl, 0, 0, TABLE_W, 2);
    lv_obj_set_style_bg_color(ptrack, ui_c(0x0E1C26), 0);
    lv_obj_set_style_bg_opa(ptrack, LV_OPA_COVER, 0);

    p.prog_fill = ui_box(ptrack, 0, 0, 0, 2);
    lv_obj_set_style_bg_color(p.prog_fill, ui_c(0x3CC8F0), 0);
    lv_obj_set_style_bg_opa(p.prog_fill, LV_OPA_COVER, 0);

    /* 15px Header bar (LISTEN/ÉCOUTE | PAYS | dB | Hz | KM) */
    p.hdr_bar = ui_box(tbl, 0, 2, TABLE_W, 15);
    lv_obj_set_style_bg_color(p.hdr_bar, ui_c(0x142C38), 0);
    lv_obj_set_style_bg_opa(p.hdr_bar, LV_OPA_COVER, 0);

    p.hdr_status = ui_text(p.hdr_bar, &ui_font_semi_12, UI_FG, "ÉCOUTE");
    lv_obj_set_pos(p.hdr_status, 3, 1);

    lv_obj_t *hp = ui_text(p.hdr_bar, &ui_font_semi_12, UI_FG, "PAYS");
    lv_obj_set_pos(hp, 212, 1);
    lv_obj_t *hd = ui_text(p.hdr_bar, &ui_font_semi_12, UI_FG, "dB");
    lv_obj_set_pos(hd, 294, 1);
    lv_obj_t *hh = ui_text(p.hdr_bar, &ui_font_semi_12, UI_FG, "Hz");
    lv_obj_set_pos(hh, 328, 1);
    lv_obj_t *hk = ui_text(p.hdr_bar, &ui_font_semi_12, UI_FG, "KM");
    lv_obj_set_pos(hk, 368, 1);

    /* 10 crisp 17px rows (y = 17 .. 186) */
    for (int i = 0; i < LIST_ROWS; i++) {
        lv_obj_t *r = ui_box(tbl, 0, 17 + i * 17, TABLE_W, 17);
        lv_obj_set_style_bg_color(r, ui_c(0x060A0F), 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, on_row_tap, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        p.row_box[i] = r;

        p.row_sep[i] = ui_box(r, 0, 0, TABLE_W, 1);
        lv_obj_set_style_bg_color(p.row_sep[i], ui_c(0x16222E), 0);
        lv_obj_set_style_bg_opa(p.row_sep[i], LV_OPA_COVER, 0);

        p.row_slot[i] = ui_text(r, &ui_font_semi_12, 0xC8D4E0, "");
        lv_obj_set_pos(p.row_slot[i], 3, 2);

        lv_obj_t *img = lv_image_create(r);
        lv_obj_set_pos(img, 16, 2);
        lv_obj_set_size(img, FT_FLAG_W, FT_FLAG_H);
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
        p.row_flag[i] = img;

        p.row_msg[i] = ui_text(r, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(p.row_msg[i], 36, 2);
        lv_obj_set_width(p.row_msg[i], 173);
        lv_label_set_long_mode(p.row_msg[i], LV_LABEL_LONG_CLIP);

        p.row_pays[i] = ui_text(r, &ui_font_semi_12, 0xDCE6F0, "");
        lv_obj_set_pos(p.row_pays[i], 212, 2);
        lv_obj_set_width(p.row_pays[i], 78);
        lv_label_set_long_mode(p.row_pays[i], LV_LABEL_LONG_CLIP);

        p.row_db[i] = ui_text(r, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(p.row_db[i], 292, 2);

        p.row_hz[i] = ui_text(r, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(p.row_hz[i], 325, 2);

        p.row_km[i] = ui_text(r, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(p.row_km[i], 366, 2);

        p.row_tick[i] = ui_box(r, TABLE_W - 3, 2, 2, 13);
        lv_obj_set_style_bg_color(p.row_tick[i], ui_c(0x5CE08A), 0);
        lv_obj_set_style_bg_opa(p.row_tick[i], LV_OPA_COVER, 0);
        lv_obj_add_flag(p.row_tick[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* Right control rail (x = 408, w = 72) */
    lv_obj_t *rail = ui_box(p.pg_list, RAIL_X, 0, RAIL_W, PANEL_H);
    lv_obj_set_style_bg_color(rail, ui_c(0x080C12), 0);
    lv_obj_set_style_bg_opa(rail, LV_OPA_COVER, 0);

    p.call_btn = ui_box(rail, 2, 2, 68, 34);
    ui_panel_style(p.call_btn, 4, 0x383E46, 0x4A525C, 0x6A7480);
    lv_obj_add_flag(p.call_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(p.call_btn, on_rail_call, LV_EVENT_CLICKED, 0);
    p.call_ico = ui_text(p.call_btn, &ui_font_semi_12, 0x5CE08A, "▶");
    lv_obj_set_pos(p.call_ico, 6, 10);
    p.call_lbl = ui_text(p.call_btn, &ui_font_semi_12, UI_FG, "APPEL");
    lv_obj_set_pos(p.call_lbl, 20, 10);

    /* 4-line status box (tappable -> opens QSO view) */
    lv_obj_t *sbox = ui_box(rail, 2, 40, 68, 68);
    lv_obj_add_flag(sbox, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sbox, on_rail_status, LV_EVENT_CLICKED, 0);
    p.st_auto  = ui_text(sbox, &ui_font_semi_12, UI_FG, "SEMI");
    lv_obj_set_pos(p.st_auto, 2, 0);
    p.st_mode  = ui_text(sbox, &ui_font_semi_12, 0x60DC8C, "FT8 RX");
    lv_obj_set_pos(p.st_mode, 2, 16);
    p.st_timer = ui_text(sbox, &ui_font_semi_12, UI_FG, "A 15.0s");
    lv_obj_set_pos(p.st_timer, 2, 32);
    p.st_sub   = ui_text(sbox, &ui_font_semi_12, UI_CYAN, "1500Hz");
    lv_obj_set_pos(p.st_sub, 2, 48);

    /* Slot [ A ] and [ B ] keys */
    p.btn_a = make_btn(rail, 2, 114, 32, 32, "A", &ui_font_semi_14,
                       0x2C343E, 0x526070, UI_FG, on_slot_ab, 0, NULL);
    p.bar_a = ui_box(p.btn_a, 4, 27, 24, 2);
    lv_obj_set_style_bg_color(p.bar_a, ui_c(0x3CC8F0), 0);
    lv_obj_set_style_bg_opa(p.bar_a, LV_OPA_COVER, 0);

    p.btn_b = make_btn(rail, 38, 114, 32, 32, "B", &ui_font_semi_14,
                       0x2C343E, 0x526070, UI_FG, on_slot_ab, 1, NULL);
    p.bar_b = ui_box(p.btn_b, 4, 27, 24, 2);
    lv_obj_set_style_bg_color(p.bar_b, ui_c(0x3CC8F0), 0);
    lv_obj_set_style_bg_opa(p.bar_b, LV_OPA_COVER, 0);

    /* Settings / Menu button */
    make_btn(rail, 2, 150, 68, 34, "MENU FT", &ui_font_semi_12,
             0x26303C, 0x4A5A6C, UI_FG, on_open_menu, 0, NULL);
}

static void build_subpage_hdr(lv_obj_t *pg, const char *title, int back_to_menu)
{
    lv_obj_set_style_bg_color(pg, ui_c(0x0A1018), 0);
    lv_obj_set_style_bg_opa(pg, LV_OPA_COVER, 0);
    lv_obj_t *bar = ui_box(pg, 0, 0, 480, 24);
    lv_obj_set_style_bg_color(bar, ui_c(0x142C38), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_t *t = ui_text(bar, &ui_font_semi_14, UI_CYAN, title);
    lv_obj_set_pos(t, 8, 4);
    make_btn(bar, 404, 2, 72, 20, "← RETOUR", &ui_font_semi_12,
             0x243444, UI_EDGE, UI_FG,
             back_to_menu ? on_open_menu : on_menu_act,
             back_to_menu ? 0 : M_BACK_LIST, NULL);
}

static void build_menu_page(void)
{
    p.pg_menu = ui_box(p.panel, 0, 0, 480, PANEL_H);
    build_subpage_hdr(p.pg_menu, "MENU & RÉGLAGES FT8 / FT4", 0);

    static const struct { const char *lbl; int act; uint32_t bg; } items[8] = {
        { "QSO / TRAMES", M_QSO,    0x182A3A },
        { "STATION / FRÉQ",M_SETUP, 0x182A3A },
        { "AUTOMATISME",  M_AUTO,   0x182A3A },
        { "HORLOGE UTC",  M_TIME,   0x182A3A },
        { "CARNET ADIF",  M_LOG,    0x182A3A },
        { "FILTRE: TOUT", M_CQONLY, 0x182A3A },
        { "VIDER LISTE",  M_CLEAR,  0x2A2418 },
        { "QUITTER FT8",  M_QUIT,   0x3C1A1C },
    };
    for (int i = 0; i < 8; i++) {
        int col = i % 4, row = i / 4;
        lv_obj_t **lo = (items[i].act == M_CQONLY) ? &p.m_cq_lbl : NULL;
        make_btn(p.pg_menu, 8 + col * 117, 34 + row * 72, 111, 62,
                 items[i].lbl, &ui_font_semi_12, items[i].bg, UI_EDGE, UI_FG,
                 on_menu_act, items[i].act, lo);
    }
}

static void build_qso_page(void)
{
    p.pg_qso = ui_box(p.panel, 0, 0, 480, PANEL_H);
    build_subpage_hdr(p.pg_qso, "SUIVI QSO & TRAME À ÉMETTRE", 0);

    p.qso_target = ui_text(p.pg_qso, &ui_font_semi_14, UI_AMBER, "Correspondant: --");
    lv_obj_set_pos(p.qso_target, 10, 30);

    p.qso_rx = ui_text(p.pg_qso, &ui_font_semi_12, 0x9EC5E8, "Dernier RX: --");
    lv_obj_set_pos(p.qso_rx, 10, 52);

    p.qso_tx = ui_text(p.pg_qso, &ui_font_semi_14, UI_GREEN, "Prochain TX: --");
    lv_obj_set_pos(p.qso_tx, 10, 72);

    static const char *const st_names[6] = { "CQ", "GRILLE", "RAPPORT", "R+RAPP", "RR73", "73" };
    for (int i = 0; i < 6; i++) {
        p.qso_st_btn[i] = make_btn(p.pg_qso, 8 + i * 78, 100, 74, 34,
                                   st_names[i], &ui_font_semi_12,
                                   0x182430, UI_EDGE, UI_FG,
                                   on_qso_stage, FT_STAGE_CQ + i, NULL);
    }

    make_btn(p.pg_qso, 8, 142, 224, 36, "▶ LANCER / ■ STOP TX", &ui_font_semi_14,
             0x1E3A2A, 0x48A068, UI_FG, on_rail_call, 0, &p.qso_send_lbl);
    make_btn(p.pg_qso, 244, 142, 228, 36, "RETOUR À L'ÉCOUTE", &ui_font_semi_14,
             0x1C2836, UI_EDGE, UI_FG, on_menu_act, M_BACK_LIST, NULL);
}

static void build_setup_page(void)
{
    p.pg_setup = ui_box(p.panel, 0, 0, 480, PANEL_H);
    build_subpage_hdr(p.pg_setup, "STATION, PROTOCOLE & BANDES", 1);

    make_btn(p.pg_setup, 8,   32, 150, 44, "INDICATIF: F4JGF", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_setup_act, S_CALL, &p.set_call_lbl);
    make_btn(p.pg_setup, 165, 32, 150, 44, "LOCATOR: JN18", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_setup_act, S_GRID, &p.set_grid_lbl);
    make_btn(p.pg_setup, 322, 32, 150, 44, "MODE: FT8 (15s)", &ui_font_semi_12,
             0x1E3246, UI_CYAN, UI_FG, on_setup_act, S_PROTO, &p.set_proto_lbl);

    make_btn(p.pg_setup, 8,   84, 150, 44, "BANDE: 20m", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_AMBER, on_setup_act, S_BAND, &p.set_band_lbl);
    make_btn(p.pg_setup, 165, 84, 44,  44, "-50", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_setup_act, S_TONE_M, NULL);
    lv_obj_t *tbox = ui_box(p.pg_setup, 213, 84, 102, 44);
    ui_panel_style(tbox, 4, 0x101822, 0x101822, UI_EDGE);
    p.set_tone_lbl = ui_text(tbox, &ui_font_semi_12, UI_CYAN, "TX 1500 Hz");
    lv_obj_center(p.set_tone_lbl);
    make_btn(p.pg_setup, 319, 84, 44,  44, "+50", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_setup_act, S_TONE_P, NULL);
    make_btn(p.pg_setup, 368, 84, 104, 44, "FIXE", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_setup_act, S_FOLLOW, &p.set_flw_lbl);

    lv_obj_t *hint = ui_text(p.pg_setup, &ui_font_semi_12, UI_DIM,
                             "Sauvegardé automatiquement sur SD (\\IC-705\\FT8.CFG)");
    lv_obj_set_pos(hint, 10, 144);
}

static void build_auto_page(void)
{
    p.pg_auto = ui_box(p.panel, 0, 0, 480, PANEL_H);
    build_subpage_hdr(p.pg_auto, "SÉQUENCEUR & AUTOMATISME QSO", 1);

    static const char *const am[3] = { "MANUEL", "SEMI-AUTO", "AUTO COMPLET" };
    for (int i = 0; i < 3; i++) {
        p.aut_mode_btn[i] = make_btn(p.pg_auto, 8 + i * 156, 32, 150, 40,
                                     am[i], &ui_font_semi_12,
                                     0x182430, UI_EDGE, UI_FG, on_auto_mode, i, NULL);
    }

    static const char *const so[4] = { "TRI: 1er REÇU", "TRI: +FORT dB", "TRI: +PROCHE", "TRI: MAX DX" };
    for (int i = 0; i < 4; i++) {
        p.aut_sort_btn[i] = make_btn(p.pg_auto, 8 + i * 117, 80, 111, 40,
                                     so[i], &ui_font_semi_12,
                                     0x182430, UI_EDGE, UI_FG, on_auto_sort, i, NULL);
    }

    make_btn(p.pg_auto, 8, 128, 56, 40, "-", &ui_font_semi_14,
             0x182636, UI_EDGE, UI_FG, on_auto_tries, -1, NULL);
    lv_obj_t *tb = ui_box(p.pg_auto, 70, 128, 170, 40);
    ui_panel_style(tb, 4, 0x101822, 0x101822, UI_EDGE);
    p.aut_tries_lbl = ui_text(tb, &ui_font_semi_12, UI_FG, "Essais max: 6");
    lv_obj_center(p.aut_tries_lbl);
    make_btn(p.pg_auto, 246, 128, 56, 40, "+", &ui_font_semi_14,
             0x182636, UI_EDGE, UI_FG, on_auto_tries, +1, NULL);
}

static void build_time_page(void)
{
    p.pg_time = ui_box(p.panel, 0, 0, 480, PANEL_H);
    build_subpage_hdr(p.pg_time, "SYNCHRONISATION HORLOGE UTC", 1);

    make_btn(p.pg_time, 8, 34, 210, 44, "SOURCE: GPS AUTO", &ui_font_semi_12,
             0x182A3A, UI_CYAN, UI_FG, on_time_act, T_SRC, &p.tim_src_lbl);

    lv_obj_t *ub = ui_box(p.pg_time, 226, 34, 246, 44);
    ui_panel_style(ub, 4, 0x101822, 0x101822, UI_EDGE);
    p.tim_utc_lbl = ui_text(ub, &ui_font_bold_16, UI_AMBER, "UTC 00:00:00");
    lv_obj_center(p.tim_utc_lbl);

    make_btn(p.pg_time, 8,   92, 108, 44, "HEURE +1", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_time_act, T_HP, NULL);
    make_btn(p.pg_time, 122, 92, 108, 44, "MIN -1", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_time_act, T_MM, NULL);
    make_btn(p.pg_time, 236, 92, 108, 44, "MIN +1", &ui_font_semi_12,
             0x182636, UI_EDGE, UI_FG, on_time_act, T_MP, NULL);
    make_btn(p.pg_time, 350, 92, 122, 44, "TOP :00 SEC", &ui_font_semi_12,
             0x1E3A2A, 0x48A068, UI_FG, on_time_act, T_ZERO, NULL);

    lv_obj_t *h = ui_text(p.pg_time, &ui_font_semi_12, UI_DIM,
                          "Sans signal GPS en intérieur: touchez TOP :00 SEC à la minute pile.");
    lv_obj_set_pos(h, 10, 148);
}

static void build_log_page(void)
{
    p.pg_log = ui_box(p.panel, 0, 0, 480, PANEL_H);
    build_subpage_hdr(p.pg_log, "CARNET DE TRAFIC (\\IC-705\\FTLOG.ADI)", 1);

    p.log_hdr = ui_text(p.pg_log, &ui_font_semi_12, UI_DIM,
                        "DATE     UTC    INDICATIF   LOC    MODE   TX / RX");
    lv_obj_set_pos(p.log_hdr, 8, 28);

    for (int i = 0; i < 7; i++) {
        p.log_row[i] = ui_text(p.pg_log, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(p.log_row[i], 8, 46 + i * 19);
        lv_obj_set_width(p.log_row[i], 418);
        lv_label_set_long_mode(p.log_row[i], LV_LABEL_LONG_CLIP);
    }

    make_btn(p.pg_log, 434, 48,  40, 56, "▲", &ui_font_semi_14,
             0x182636, UI_EDGE, UI_FG, on_log_scroll, -1, NULL);
    make_btn(p.pg_log, 434, 114, 40, 56, "▼", &ui_font_semi_14,
             0x182636, UI_EDGE, UI_FG, on_log_scroll, +1, NULL);
}

static void build_kbd_page(void)
{
    p.pg_kbd = ui_box(p.panel, 0, 0, 480, PANEL_H);
    lv_obj_set_style_bg_color(p.pg_kbd, ui_c(0x0A1018), 0);
    lv_obj_set_style_bg_opa(p.pg_kbd, LV_OPA_COVER, 0);

    p.kbd_title = ui_text(p.pg_kbd, &ui_font_semi_12, UI_DIM, "SAISIE");
    lv_obj_set_pos(p.kbd_title, 8, 4);

    lv_obj_t *vb = ui_box(p.pg_kbd, 196, 2, 140, 22);
    ui_panel_style(vb, 3, 0x101C28, 0x101C28, UI_CYAN);
    p.kbd_val = ui_text(vb, &ui_font_semi_14, UI_AMBER, "");
    lv_obj_center(p.kbd_val);

    make_btn(p.pg_kbd, 342, 2, 64, 22, "ANNUL.", &ui_font_semi_12,
             0x2A2020, UI_EDGE, UI_FG, on_kbd_key, -3, NULL);
    make_btn(p.pg_kbd, 410, 2, 64, 22, "VALIDER", &ui_font_semi_12,
             0x1C3A28, 0x48A068, UI_FG, on_kbd_key, -2, NULL);

    static const char *const rows[4] = {
        "1234567890",
        "AZERTYUIOP",
        "QSDFGHJKLM",
        "WXCVBN/"
    };
    for (int r = 0; r < 4; r++) {
        int len = (int)strlen(rows[r]);
        for (int c = 0; c < len; c++) {
            char s[2] = { rows[r][c], 0 };
            make_btn(p.pg_kbd, 6 + c * 47, 28 + r * 38, 44, 35,
                     s, &ui_font_semi_14, 0x182432, UI_EDGE, UI_FG,
                     on_kbd_key, (intptr_t)(unsigned char)rows[r][c], NULL);
        }
    }
    make_btn(p.pg_kbd, 340, 142, 132, 35, "⌫ EFFACER", &ui_font_semi_12,
             0x362020, UI_EDGE, UI_FG, on_kbd_key, -1, NULL);
}

/* ---- Public lifecycle ---- */
void ft8_panel_create(lv_obj_t *screen)
{
    memset(&p, 0, sizeof(p));
    p.sel_idx = -1;
    p.band_idx = 3; /* 20m 14.074 MHz default */

    p.panel = ui_box(screen, 0, PANEL_Y, 480, PANEL_H);
    lv_obj_set_style_bg_color(p.panel, ui_c(0x060A0F), 0);
    lv_obj_set_style_bg_opa(p.panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(p.panel, LV_OBJ_FLAG_HIDDEN);

    build_list_page();
    build_menu_page();
    build_qso_page();
    build_setup_page();
    build_auto_page();
    build_time_page();
    build_log_page();
    build_kbd_page();
    show_page(PAGE_LIST);
}

void ft8_panel_open(int is_ft4)
{
    uint32_t hz = radio.hz;
    if (radio.mode != RADIO_USB || hz < 1800000u || hz > 54000000u) {
        hz = is_ft4 ? 14080000u : 14074000u;
        p.band_idx = 3;
    }
    radio_request(hz, RADIO_USB);
    ft8_set_active(1, is_ft4);
    p.sel_idx = -1;
    p.scroll = 0;
    if (p.panel) {
        lv_obj_remove_flag(p.panel, LV_OBJ_FLAG_HIDDEN);
        show_page(PAGE_LIST);
    }
}

void ft8_panel_close(void)
{
    ft8_set_active(0, 0);
    if (p.panel)
        lv_obj_add_flag(p.panel, LV_OBJ_FLAG_HIDDEN);
}

int ft8_panel_key_exit(void)
{
    if (!ft8_is_active()) return 0;
    if (p.page == PAGE_KBD) {
        show_page(PAGE_SETUP);
        return 1;
    }
    if (p.page != PAGE_LIST) {
        show_page(PAGE_LIST);
        return 1;
    }
    ft8_panel_close();
    return 1;
}

int ft8_panel_dial(int steps)
{
    if (!ft8_is_active()) return 0;
    if (p.page == PAGE_LOG) {
        p.log_scroll += steps;
        if (p.log_scroll < 0) p.log_scroll = 0;
        ft8_panel_sync();
        return 1;
    }
    return 0; /* On PAGE_LIST, keep physical VFO dial tuning frequency! */
}

void ft8_panel_sync(void)
{
    if (!p.panel) return;
    if (!ft8_is_active()) {
        lv_obj_add_flag(p.panel, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    /* If user changed mode away from USB via band/memory, auto-pause FT8 overlay */
    if (radio.rx && radio.mode != RADIO_USB) {
        ft8_panel_close();
        return;
    }
    lv_obj_remove_flag(p.panel, LV_OBJ_FLAG_HIDDEN);

    ft8_ui_tick();
    struct ft8_state_snap st;
    ft8_get_state(&st);

    if (p.page == PAGE_LIST) {
        int pw = (st.slot_pct * TABLE_W) / 1000;
        lv_obj_set_width(p.prog_fill, pw);
        uint32_t pcol = st.transmitting ? 0xF45048 : (st.tx_armed ? 0xF5A623 : 0x3CC8F0);
        lv_obj_set_style_bg_color(p.prog_fill, ui_c(pcol), 0);

        if (st.transmitting) {
            lv_obj_set_style_bg_color(p.hdr_bar, ui_c(0x9E1B1E), 0);
            lv_label_set_text_fmt(p.hdr_status, "TX   %s", st.tx_msg);
        } else if (st.tx_armed) {
            lv_obj_set_style_bg_color(p.hdr_bar, ui_c(0x1E3A4A), 0);
            lv_label_set_text_fmt(p.hdr_status, "ATTENTE %s", st.tx_msg);
        } else {
            lv_obj_set_style_bg_color(p.hdr_bar, ui_c(0x142C38), 0);
            lv_label_set_text(p.hdr_status, st.cq_only ? "ÉCOUTE (CQ)" : "ÉCOUTE");
        }

        /* Call / Stop button */
        if (st.tx_armed || st.transmitting) {
            ui_panel_style(p.call_btn, 4, 0x482022, 0x5A282A, 0xD84848);
            lv_obj_set_style_text_color(p.call_ico, ui_c(0xF45048), 0);
            lv_label_set_text(p.call_ico, "■");
            lv_label_set_text(p.call_lbl, "STOP");
        } else {
            ui_panel_style(p.call_btn, 4, 0x383E46, 0x4A525C, 0x6A7480);
            lv_obj_set_style_text_color(p.call_ico, ui_c(0x5CE08A), 0);
            lv_label_set_text(p.call_ico, "▶");
            lv_label_set_text(p.call_lbl, "APPEL");
        }

        static const char *const anames[3] = { "MANUEL", "SEMI", "AUTO" };
        lv_label_set_text(p.st_auto, anames[st.auto_mode % 3]);
        lv_label_set_text_fmt(p.st_mode, "%s %s",
                              st.is_ft4 ? "FT4" : "FT8",
                              st.transmitting ? "TX" : "RX");
        lv_obj_set_style_text_color(p.st_mode, ui_c(st.transmitting ? UI_RED : UI_GREEN), 0);
        lv_label_set_text_fmt(p.st_timer, "%c %02u.%us",
                              (st.cur_slot & 1u) ? 'B' : 'A',
                              st.slot_rem_ds / 10u, st.slot_rem_ds % 10u);
        if (st.tx_armed || st.transmitting) {
            lv_label_set_text_fmt(p.st_sub, "%u/%u %s",
                                  (unsigned)st.tries, (unsigned)st.max_tries,
                                  st.stage == FT_STAGE_CQ ? "CQ" : st.target_call);
        } else if (st.target_call[0]) {
            lv_label_set_text(p.st_sub, st.target_call);
        } else {
            lv_label_set_text_fmt(p.st_sub, "%uHz", st.tx_hz);
        }

        if (st.slot_parity == 0) {
            lv_obj_remove_flag(p.bar_a, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(p.bar_b, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(p.bar_a, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(p.bar_b, LV_OBJ_FLAG_HIDDEN);
        }

        p.row_n = ft8_get_rows(p.rows, FT8_MAX_MSGS, st.cq_only);
        if (p.scroll > p.row_n - LIST_ROWS) p.scroll = p.row_n - LIST_ROWS;
        if (p.scroll < 0) p.scroll = 0;

        for (int i = 0; i < LIST_ROWS; i++) {
            int idx = p.scroll + i;
            if (idx >= p.row_n) {
                lv_obj_set_style_bg_color(p.row_box[i], ui_c(0x060A0F), 0);
                lv_obj_set_style_bg_color(p.row_sep[i], ui_c(0x16222E), 0);
                lv_label_set_text(p.row_slot[i], "");
                lv_obj_add_flag(p.row_flag[i], LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(p.row_msg[i], "");
                lv_label_set_text(p.row_pays[i], "");
                lv_label_set_text(p.row_db[i], "");
                lv_label_set_text(p.row_hz[i], "");
                lv_label_set_text(p.row_km[i], "");
                lv_obj_add_flag(p.row_tick[i], LV_OBJ_FLAG_HIDDEN);
                continue;
            }
            const struct ft8_rx_row *r = &p.rows[idx];
            int sel = (idx == p.sel_idx);
            lv_obj_set_style_bg_color(p.row_box[i], ui_c(sel ? 0x163048 : 0x060A0F), 0);

            /* Bright blue slot separator line between Slot A and Slot B batches */
            int new_batch = (i > 0 && idx > 0 && p.rows[idx - 1].slot != r->slot);
            lv_obj_set_style_bg_color(p.row_sep[i], ui_c(new_batch ? 0x2CA8E0 : 0x16222E), 0);

            lv_label_set_text(p.row_slot[i], (r->slot & 1u) ? "B" : "A");

            if (r->dxcc.flag_packed) {
                ft_flag_expand(r->dxcc.flag_packed, p.flag_px[i]);
                p.flag_dsc[i].header.magic = LV_IMAGE_HEADER_MAGIC;
                p.flag_dsc[i].header.cf = LV_COLOR_FORMAT_RGB565;
                p.flag_dsc[i].header.w = FT_FLAG_W;
                p.flag_dsc[i].header.h = FT_FLAG_H;
                p.flag_dsc[i].header.stride = FT_FLAG_W * 2;
                p.flag_dsc[i].data_size = FT_FLAG_W * FT_FLAG_H * 2;
                p.flag_dsc[i].data = (const uint8_t *)p.flag_px[i];
                lv_image_set_src(p.row_flag[i], &p.flag_dsc[i]);
                lv_obj_remove_flag(p.row_flag[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(p.row_flag[i], LV_OBJ_FLAG_HIDDEN);
            }

            uint32_t mcol = r->is_to_me ? 0x5CE08A
                          : r->worked   ? 0x788C9E
                          : r->is_cq    ? 0xF2C97D
                                        : UI_FG;
            lv_obj_set_style_text_color(p.row_msg[i], ui_c(mcol), 0);
            lv_label_set_text(p.row_msg[i], r->text);

            lv_label_set_text(p.row_pays[i], r->dxcc.name_fr ? r->dxcc.name_fr : "---");
            lv_label_set_text_fmt(p.row_db[i], "%+d", (int)r->snr);
            lv_label_set_text_fmt(p.row_hz[i], "%u", (unsigned)r->freq_hz);
            if (r->dist_km >= 0)
                lv_label_set_text_fmt(p.row_km[i], "%d", (int)r->dist_km);
            else
                lv_label_set_text(p.row_km[i], "--");

            if (r->is_to_me) lv_obj_remove_flag(p.row_tick[i], LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(p.row_tick[i], LV_OBJ_FLAG_HIDDEN);
        }
    } else if (p.page == PAGE_MENU) {
        lv_label_set_text(p.m_cq_lbl, st.cq_only ? "FILTRE: CQ SEUL" : "FILTRE: TOUT");
    } else if (p.page == PAGE_QSO) {
        lv_label_set_text_fmt(p.qso_target, "Correspondant: %s %s   (Slot %c, %u Hz)",
                              st.target_call[0] ? st.target_call : "CQ",
                              st.target_grid,
                              st.slot_parity ? 'B' : 'A',
                              (unsigned)st.tx_hz);
        lv_label_set_text_fmt(p.qso_rx, "Dernier RX: %s", st.last_rx_msg[0] ? st.last_rx_msg : "--");
        lv_label_set_text_fmt(p.qso_tx, "Prochain TX: %s", st.tx_msg[0] ? st.tx_msg : "CQ");
        for (int i = 0; i < 6; i++) {
            int active = (st.stage == FT_STAGE_CQ + i);
            ui_panel_style(p.qso_st_btn[i], 4, active ? 0x1E4660 : 0x182430,
                           active ? 0x1E4660 : 0x182430, active ? UI_CYAN : UI_EDGE);
        }
        lv_label_set_text(p.qso_send_lbl,
                          (st.tx_armed || st.transmitting) ? "■ ARRÊTER L'ÉMISSION" : "▶ ARMER / ÉMETTRE");
    } else if (p.page == PAGE_SETUP) {
        lv_label_set_text_fmt(p.set_call_lbl, "INDICATIF: %s", st.my_call);
        lv_label_set_text_fmt(p.set_grid_lbl, "LOCATOR: %s", st.my_grid);
        lv_label_set_text(p.set_proto_lbl, st.is_ft4 ? "MODE: FT4 (7.5s)" : "MODE: FT8 (15s)");
        lv_label_set_text_fmt(p.set_tone_lbl, "TX %u Hz", (unsigned)st.tx_hz);
        lv_label_set_text(p.set_flw_lbl, st.follow_rx_hz ? "SUIVRE RX" : "FRÉQ FIXE");
        lv_label_set_text_fmt(p.set_band_lbl, "BANDE: %s", ft_bands[p.band_idx].label);
    } else if (p.page == PAGE_AUTO) {
        for (int i = 0; i < 3; i++) {
            int a = (st.auto_mode == i);
            ui_panel_style(p.aut_mode_btn[i], 4, a ? 0x1E4660 : 0x182430,
                           a ? 0x1E4660 : 0x182430, a ? UI_CYAN : UI_EDGE);
        }
        for (int i = 0; i < 4; i++) {
            int a = (st.sort_order == i);
            ui_panel_style(p.aut_sort_btn[i], 4, a ? 0x1E4660 : 0x182430,
                           a ? 0x1E4660 : 0x182430, a ? UI_CYAN : UI_EDGE);
        }
        lv_label_set_text_fmt(p.aut_tries_lbl, "Essais max: %u", (unsigned)st.max_tries);
    } else if (p.page == PAGE_TIME) {
        lv_label_set_text(p.tim_src_lbl, st.use_gps_time ? "SOURCE: GPS AUTO" : "SOURCE: MANUELLE");
        lv_label_set_text_fmt(p.tim_utc_lbl, "UTC %02u:%02u:%02u %s",
                              st.utc_hh, st.utc_mm, st.utc_ss,
                              st.utc_valid ? "(OK)" : "(LIBRE)");
    } else if (p.page == PAGE_LOG) {
        struct ft8_log_entry logs[FT8_MAX_LOG];
        int nl = ft8_get_logs(logs, FT8_MAX_LOG);
        if (p.log_scroll > nl - 7) p.log_scroll = nl - 7;
        if (p.log_scroll < 0) p.log_scroll = 0;
        for (int i = 0; i < 7; i++) {
            int idx = p.log_scroll + i;
            if (idx >= nl) {
                lv_label_set_text(p.log_row[i], i == 0 && nl == 0 ? "Aucun QSO enregistré dans FTLOG.ADI." : "");
                continue;
            }
            const struct ft8_log_entry *e = &logs[idx];
            lv_label_set_text_fmt(p.log_row[i], "%s  %s  %-10s %-6s %-4s  %+03d / %+03d",
                                  e->date, e->time, e->call,
                                  e->grid[0] ? e->grid : "----",
                                  e->mode[0] ? e->mode : "FT8",
                                  (int)e->rst_sent, (int)e->rst_rcvd);
        }
    }
}
