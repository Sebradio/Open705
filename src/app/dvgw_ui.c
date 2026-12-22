/* Dedicated 480x249 MMDVM / Pi-Star Mode screen (dvgw_ui.h):
 * - Same approved 480x249 dashboard: Header, Giant TG/Reflector, Live QSO/TX + VU, Last Heard, 5 Softkeys
 * - RESEAU overlay dissociated into 6 mode tabs (DMR, YSF, D-STAR, M17, P25, NXDN)
 * - TG / NUM overlay with numeric keypad + scrollable named France/World/Parrot TG directory
 * - Safe 0W RF Network TX via physical mic PTT (radio_net_tx_hook) OR tactile PTT button! */
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "dvgw.h"
#include "dvgw_ui.h"
#include "ids.h"
#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "remote.h"
#include "theme.h"
#include "voc_cmd.h"
#include "wifi.h"

#define VU_SEGS   18
#define LH_ROWS   3
#define NET_ROWS  4
#define FAV_ROWS  4

enum {
    OV_NONE = 0,
    OV_KEYPAD,
    OV_NETWORK,
};

enum {
    K_TG = 1, K_NET, K_PTT, K_WIFI, K_RF,
    KP_0 = 20, KP_1, KP_2, KP_3, KP_4, KP_5, KP_6, KP_7, KP_8, KP_9,
    KP_CLR, KP_BKSP, KP_CANCEL, KP_OK, KP_TO_DMR,
    KP_FAV_UP = 38, KP_FAV_DN = 39,
    KP_FAV0 = 40, /* +0..3 visible slots */
    KP_MOD0 = 50, /* 'A'..'H' */
    NET_TAB0 = 60, /* +0..5 mode tabs */
    NET_UP = 70, NET_DN, NET_DECO, NET_CLOSE,
};

struct tg_fav {
    uint32_t tg;
    const char *label;
};

static const struct tg_fav dmr_favs[] = {
    { 20899, "RI49" },
    { 208,   "France" },
    { 9990,  "Parrot" },
    { 20800, "Franco" },
    { 2081,  "FR Nord" },
    { 2082,  "FR Est" },
    { 2083,  "FR S-Est" },
    { 2084,  "FR Sud" },
    { 2085,  "FR S-O" },
    { 2086,  "FR Ouest" },
    { 2087,  "FR Ctr" },
    { 2088,  "FR IDF" },
    { 2089,  "FR DOM" },
    { 91,    "Monde" },
    { 92,    "Europe" },
    { 93,    "Ameriq" },
};
#define N_FAVS ((int)(sizeof dmr_favs / sizeof dmr_favs[0]))

static struct {
    lv_obj_t *root;
    /* Header */
    lv_obj_t *proto_box, *proto_lbl, *srv_lbl, *id_lbl, *ts_box, *ts_lbl, *dot;
    /* Main card */
    lv_obj_t *tg_kind, *tg_big, *tg_sub;
    lv_obj_t *qso_box, *qso_lbl, *qso_timer, *caller_lbl, *caller_meta, *vu_lbl;
    lv_obj_t *vu[VU_SEGS];
    /* Last Heard */
    lv_obj_t *lh_row[LH_ROWS], *lh_call[LH_ROWS], *lh_info[LH_ROWS], *lh_tg[LH_ROWS], *lh_dur[LH_ROWS];
    /* Bottom keys */
    lv_obj_t *ptt_btn, *ptt_lbl;
    /* Overlays */
    lv_obj_t *ov;
    int ov_kind;
    /* Keypad state */
    lv_obj_t *kp_disp;
    lv_obj_t *kp_fav_btn[FAV_ROWS], *kp_fav_lbl[FAV_ROWS];
    int fav_top;
    char kp_buf[10];
    /* Network picker state (dissociated by mode group!) */
    int net_grp;
    int net_top;
    lv_obj_t *net_tab[DVGW_GRP_COUNT];
    lv_obj_t *net_row[NET_ROWS], *net_p[NET_ROWS], *net_n[NET_ROWS], *net_i[NET_ROWS];
    int net_map[DVGW_MAX];
    int net_cnt;
    /* Selection & refresh tracking */
    int sel;
    uint32_t last_seq;
    int last_wifi;
    int last_vu;
    uint32_t last_tick;
    void (*exit_rf)(void);
    void (*open_wifi)(void);
} ui;

static uint32_t proto_color(int p)
{
    switch (p) {
    case DVGW_M17:  return UI_CYAN;
    case DVGW_YSF:  return UI_AMBER;
    case DVGW_DCS:
    case DVGW_REF:  return UI_GREEN;
    case DVGW_DMR:  return 0x60A8FF;
    case DVGW_P25:  return UI_VIOLET;
    case DVGW_NXDN: return 0xFF8C69;
    default:        return UI_DIM;
    }
}

static uint32_t proto_bg(int p)
{
    switch (p) {
    case DVGW_M17:  return 0x0F3847;
    case DVGW_YSF:  return 0x452F0C;
    case DVGW_DCS:
    case DVGW_REF:  return 0x103B24;
    case DVGW_DMR:  return 0x14335A;
    case DVGW_P25:  return 0x2A1F4D;
    case DVGW_NXDN: return 0x452218;
    default:        return UI_PANEL;
    }
}

static const char *codec_name(int p)
{
    switch (p) {
    case DVGW_M17:  return "CODEC 2";
    case DVGW_YSF:  return "YSF V/D";
    case DVGW_DCS:
    case DVGW_REF:  return "AMBE";
    case DVGW_DMR:  return "AMBE+2";
    case DVGW_P25:  return "IMBE";
    case DVGW_NXDN: return "AMBE+2";
    default:        return "DV";
    }
}

static void close_overlay(void)
{
    if (ui.ov) {
        lv_obj_delete(ui.ov);
        ui.ov = 0;
    }
    ui.ov_kind = OV_NONE;
}

static void refresh_net_rows(void);
static void refresh_main(void);

/* ------------------------------------------------------------ Network picker overlay (6 mode tabs) */

static void rebuild_net_map(void)
{
    int n = dvgw_count();

    ui.net_cnt = 0;
    for (int i = 0; i < n; i++) {
        struct dvgw_entry e;
        if (dvgw_get(i, &e) && dvgw_group_of(e.proto) == ui.net_grp)
            ui.net_map[ui.net_cnt++] = i;
    }
    if (ui.net_top > ui.net_cnt - NET_ROWS)
        ui.net_top = ui.net_cnt > NET_ROWS ? ui.net_cnt - NET_ROWS : 0;
    if (ui.net_top < 0)
        ui.net_top = 0;
}

static void on_net_row(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    int pos = ui.net_top + i;

    if (pos >= 0 && pos < ui.net_cnt) {
        ui.sel = ui.net_map[pos];
        dvgw_connect(ui.sel);
        close_overlay();
        refresh_main();
    }
}

static void on_net_key(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);

    if (k >= NET_TAB0 && k < NET_TAB0 + DVGW_GRP_COUNT) {
        ui.net_grp = k - NET_TAB0;
        ui.net_top = 0;
        rebuild_net_map();
        refresh_net_rows();
        return;
    }
    if (k == NET_UP && ui.net_top > 0) {
        ui.net_top--;
        refresh_net_rows();
    } else if (k == NET_DN && ui.net_top + NET_ROWS < ui.net_cnt) {
        ui.net_top++;
        refresh_net_rows();
    } else if (k == NET_DECO) {
        dvgw_disconnect();
        close_overlay();
        refresh_main();
    } else if (k == NET_CLOSE) {
        close_overlay();
    }
}

static void refresh_net_rows(void)
{
    struct dvgw_status s;
    char t[32];

    if (ui.ov_kind != OV_NETWORK || !ui.ov)
        return;
    dvgw_status_get(&s);

    for (int g = 0; g < DVGW_GRP_COUNT; g++)
        ui_tile_style(ui.net_tab[g], g == ui.net_grp ? UI_TILE_CYAN : UI_TILE_NORMAL);

    for (int i = 0; i < NET_ROWS; i++) {
        int pos = ui.net_top + i;
        struct dvgw_entry e;

        if (pos >= ui.net_cnt || !dvgw_get(ui.net_map[pos], &e)) {
            lv_obj_add_flag(ui.net_row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(ui.net_row[i], LV_OBJ_FLAG_HIDDEN);
        int idx = ui.net_map[pos];
        int is_act = (idx == s.active_idx);
        ui_panel_style(ui.net_row[i], 4,
                       is_act ? 0x102E22 : UI_PANEL,
                       is_act ? 0x163C2C : UI_PANEL_HI,
                       is_act ? UI_GREEN : UI_EDGE);
        lv_label_set_text(ui.net_p[i], dvgw_proto_name(e.proto));
        lv_obj_set_style_text_color(ui.net_p[i], ui_c(proto_color(e.proto)), 0);
        lv_label_set_text(ui.net_n[i], e.name);
        if ((e.proto == DVGW_DMR || e.proto == DVGW_P25 || e.proto == DVGW_NXDN) && e.tg)
            lv_snprintf(t, sizeof t, "TG %lu", (unsigned long)e.tg);
        else if (e.proto == DVGW_M17 || e.proto == DVGW_DCS || e.proto == DVGW_REF)
            lv_snprintf(t, sizeof t, "Mod %c", e.module ? e.module : 'C');
        else
            lv_snprintf(t, sizeof t, ":%u", (unsigned)e.port);
        lv_label_set_text(ui.net_i[i], t);
        lv_obj_set_style_text_color(ui.net_i[i], ui_c(is_act ? UI_GREEN : UI_DIM), 0);
    }
}

static void open_network_overlay(void)
{
    struct dvgw_status s;
    struct dvgw_entry e;

    dvgw_status_get(&s);
    if (s.active_idx >= 0)
        ui.net_grp = dvgw_group_of(s.proto);
    else if (dvgw_get(ui.sel, &e))
        ui.net_grp = dvgw_group_of(e.proto);
    else
        ui.net_grp = DVGW_GRP_DMR;

    close_overlay();
    ui.ov_kind = OV_NETWORK;
    ui.net_top = 0;
    rebuild_net_map();

    ui.ov = ui_box(ui.root, 0, 0, 480, 249);
    lv_obj_set_style_bg_opa(ui.ov, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ui.ov, ui_c(0x090D14), 0);
    lv_obj_add_flag(ui.ov, LV_OBJ_FLAG_CLICKABLE);

    /* 6 dissociated Pi-Star mode tabs across the top (y=4..32) */
    for (int g = 0; g < DVGW_GRP_COUNT; g++) {
        lv_obj_t *tb = ui_box(ui.ov, 6 + g * 79, 4, 75, 28), *l;
        ui_tile_style(tb, g == ui.net_grp ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_add_flag(tb, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tb, on_net_key, LV_EVENT_CLICKED, (void *)(intptr_t)(NET_TAB0 + g));
        l = ui_text(tb, &ui_font_semi_14, UI_FG, dvgw_group_name(g));
        lv_obj_center(l);
        ui.net_tab[g] = tb;
    }

    for (int i = 0; i < NET_ROWS; i++) {
        lv_obj_t *r = ui_box(ui.ov, 6, 38 + i * 40, 394, 35);

        ui_panel_style(r, 4, UI_PANEL, UI_PANEL_HI, UI_EDGE);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, on_net_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        ui.net_row[i] = r;

        ui.net_p[i] = ui_text(r, &ui_font_semi_14, UI_CYAN, "");
        lv_obj_set_pos(ui.net_p[i], 8, 9);

        ui.net_n[i] = ui_text(r, &ui_font_bold_16, UI_FG, "");
        lv_obj_set_pos(ui.net_n[i], 70, 8);
        lv_obj_set_width(ui.net_n[i], 228);
        lv_label_set_long_mode(ui.net_n[i], LV_LABEL_LONG_CLIP);

        ui.net_i[i] = ui_text(r, &ui_font_semi_14, UI_DIM, "");
        lv_obj_align(ui.net_i[i], LV_ALIGN_RIGHT_MID, -8, 0);
    }

    static const struct { int y, h, id; const char *t; uint32_t col; } side[4] = {
        { 38,  46, NET_UP,    "UP",    UI_FG },
        { 88,  46, NET_DN,    "DN",    UI_FG },
        { 138, 36, NET_DECO,  "DECO",  UI_AMBER },
        { 178, 36, NET_CLOSE, "FERM.", UI_FG },
    };
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = ui_box(ui.ov, 406, side[i].y, 68, side[i].h), *l;
        ui_tile_style(b, UI_TILE_NORMAL);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, on_net_key, LV_EVENT_CLICKED, (void *)(intptr_t)side[i].id);
        l = ui_text(b, &ui_font_bold_16, side[i].col, side[i].t);
        lv_obj_center(l);
    }

    lv_obj_t *hint = ui_text(ui.ov, &ui_font_semi_12, UI_DIM,
                             "Modes Pi-Star dissocies (DVGW.TXT) - Touchez un serveur");
    lv_obj_set_pos(hint, 8, 224);
    refresh_net_rows();
}

/* ------------------------------------------------------------ Direct TG Keypad / Module overlay */

static void open_keypad_overlay(int force_dmr);

static void refresh_fav_rows(void)
{
    char ft[28];

    if (ui.ov_kind != OV_KEYPAD || !ui.kp_fav_btn[0])
        return;
    for (int i = 0; i < FAV_ROWS; i++) {
        int idx = ui.fav_top + i;
        if (idx >= N_FAVS) {
            lv_obj_add_flag(ui.kp_fav_btn[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(ui.kp_fav_btn[i], LV_OBJ_FLAG_HIDDEN);
        lv_snprintf(ft, sizeof ft, "%s %lu", dmr_favs[idx].label, (unsigned long)dmr_favs[idx].tg);
        lv_label_set_text(ui.kp_fav_lbl[i], ft);
    }
}

static void on_kp(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    int len = (int)strlen(ui.kp_buf);

    if (id >= KP_0 && id <= KP_9) {
        char d = (char)('0' + (id - KP_0));
        if (len == 1 && ui.kp_buf[0] == '0') {
            ui.kp_buf[0] = d;
        } else if (len < 7) {
            ui.kp_buf[len] = d;
            ui.kp_buf[len + 1] = 0;
        }
        lv_label_set_text(ui.kp_disp, ui.kp_buf);
        return;
    }
    if (id == KP_CLR) {
        ui.kp_buf[0] = '0'; ui.kp_buf[1] = 0;
        lv_label_set_text(ui.kp_disp, ui.kp_buf);
        return;
    }
    if (id == KP_BKSP) {
        if (len > 1) ui.kp_buf[len - 1] = 0;
        else ui.kp_buf[0] = '0';
        lv_label_set_text(ui.kp_disp, ui.kp_buf);
        return;
    }
    if (id == KP_CANCEL) {
        close_overlay();
        return;
    }
    if (id == KP_OK) {
        int ok = 1;
        uint32_t tg = parse_number(ui.kp_buf, 10, &ok);
        if (ok && tg <= 16777215u) {
            if (dvgw_set_tg(tg) < 0)
                menu_ui_note_in("Aucun serveur DMR dans DVGW.TXT", UI_AMBER);
        }
        close_overlay();
        refresh_main();
        return;
    }
    if (id == KP_FAV_UP && ui.fav_top > 0) {
        ui.fav_top -= FAV_ROWS;
        if (ui.fav_top < 0) ui.fav_top = 0;
        refresh_fav_rows();
        return;
    }
    if (id == KP_FAV_DN && ui.fav_top + FAV_ROWS < N_FAVS) {
        ui.fav_top += FAV_ROWS;
        refresh_fav_rows();
        return;
    }
    if (id >= KP_FAV0 && id < KP_FAV0 + FAV_ROWS) {
        int idx = ui.fav_top + (id - KP_FAV0);
        if (idx < N_FAVS) {
            if (dvgw_set_tg(dmr_favs[idx].tg) < 0)
                menu_ui_note_in("Aucun serveur DMR dans DVGW.TXT", UI_AMBER);
        }
        close_overlay();
        refresh_main();
        return;
    }
    if (id == KP_TO_DMR) {
        open_keypad_overlay(1);
        return;
    }
    if (id >= KP_MOD0 && id < KP_MOD0 + 8) {
        dvgw_set_module((char)('A' + (id - KP_MOD0)));
        close_overlay();
        refresh_main();
        return;
    }
}

static lv_obj_t *kp_btn(lv_obj_t *p, int x, int y, int w, int h, const char *txt, int id,
                        enum ui_tile_look look, uint32_t col, lv_obj_t **out_l)
{
    lv_obj_t *b = ui_box(p, x, y, w, h), *l;

    ui_tile_style(b, look);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_kp, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    l = ui_text(b, &ui_font_bold_16, col, txt);
    lv_obj_center(l);
    if (out_l)
        *out_l = l;
    return b;
}

static void open_keypad_overlay(int force_dmr)
{
    struct dvgw_status s;
    struct dvgw_entry e;
    int proto = DVGW_DMR;

    dvgw_status_get(&s);
    if (!force_dmr) {
        if (s.active_idx >= 0)
            proto = s.proto;
        else if (dvgw_get(ui.sel, &e))
            proto = e.proto;
    }

    close_overlay();
    ui.ov_kind = OV_KEYPAD;
    ui.kp_fav_btn[0] = 0;
    ui.ov = ui_box(ui.root, 0, 0, 480, 249);
    lv_obj_set_style_bg_opa(ui.ov, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ui.ov, ui_c(0x090D14), 0);
    lv_obj_add_flag(ui.ov, LV_OBJ_FLAG_CLICKABLE);

    /* Module A..H picker for M17 / D-STAR DCS / REF */
    if (proto == DVGW_M17 || proto == DVGW_DCS || proto == DVGW_REF) {
        lv_obj_t *ttl = ui_text(ui.ov, &ui_font_bold_16, UI_CYAN, "CHOIX MODULE REFLECTEUR (A - H)");
        lv_obj_set_pos(ttl, 12, 10);

        for (int i = 0; i < 8; i++) {
            char m[4];
            m[0] = (char)('A' + i);
            m[1] = 0;
            int is_cur = (s.active_idx >= 0 && s.module == m[0]);
            kp_btn(ui.ov, 14 + (i % 4) * 114, 46 + (i / 4) * 66, 104, 56, m, KP_MOD0 + i,
                   is_cur ? UI_TILE_CYAN : UI_TILE_NORMAL, UI_FG, 0);
        }
        kp_btn(ui.ov, 14, 196, 220, 38, "SAISIR UN TG DMR", KP_TO_DMR, UI_TILE_NORMAL, UI_CYAN, 0);
        kp_btn(ui.ov, 356, 196, 110, 38, "ANNULER", KP_CANCEL, UI_TILE_NORMAL, UI_FG, 0);
        return;
    }

    /* DMR Direct Talkgroup Numeric Keypad + Scrollable Named TG Directory (16 FR/World TGs) */
    lv_obj_t *ttl = ui_text(ui.ov, &ui_font_bold_16, UI_CYAN, "SAISIE DIRECTE TG (DMR)");
    lv_obj_set_pos(ttl, 10, 8);

    lv_obj_t *dbox = ui_box(ui.ov, 250, 4, 220, 34);
    ui_panel_style(dbox, 4, 0x0A1018, 0x0D1520, UI_CYAN);
    if (s.active_idx >= 0 && s.proto == DVGW_DMR && s.tg)
        lv_snprintf(ui.kp_buf, sizeof ui.kp_buf, "%lu", (unsigned long)s.tg);
    else
        lv_snprintf(ui.kp_buf, sizeof ui.kp_buf, "20899");
    ui.kp_disp = ui_text(dbox, &ui_font_bold_18, UI_FG, ui.kp_buf);
    lv_obj_align(ui.kp_disp, LV_ALIGN_RIGHT_MID, -10, 0);

    static const struct { int c, r, w, id; const char *t; int look; uint32_t col; } keys[] = {
        { 0, 0, 1, KP_1, "1", UI_TILE_NORMAL, UI_FG },
        { 1, 0, 1, KP_2, "2", UI_TILE_NORMAL, UI_FG },
        { 2, 0, 1, KP_3, "3", UI_TILE_NORMAL, UI_FG },
        { 3, 0, 1, KP_CLR, "EFF", UI_TILE_NORMAL, UI_RED },
        { 0, 1, 1, KP_4, "4", UI_TILE_NORMAL, UI_FG },
        { 1, 1, 1, KP_5, "5", UI_TILE_NORMAL, UI_FG },
        { 2, 1, 1, KP_6, "6", UI_TILE_NORMAL, UI_FG },
        { 3, 1, 1, KP_BKSP, "<", UI_TILE_NORMAL, UI_AMBER },
        { 0, 2, 1, KP_7, "7", UI_TILE_NORMAL, UI_FG },
        { 1, 2, 1, KP_8, "8", UI_TILE_NORMAL, UI_FG },
        { 2, 2, 1, KP_9, "9", UI_TILE_NORMAL, UI_FG },
        { 3, 2, 1, KP_CANCEL, "ANN", UI_TILE_NORMAL, UI_DIM },
        { 0, 3, 2, KP_0, "0", UI_TILE_NORMAL, UI_FG },
        { 2, 3, 2, KP_OK, "VALIDER TG", UI_TILE_CYAN, UI_GREEN },
    };
    for (int i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++) {
        int x = 10 + keys[i].c * 79;
        int y = 44 + keys[i].r * 49;
        int w = keys[i].w * 79 - 5;
        kp_btn(ui.ov, x, y, w, 44, keys[i].t, keys[i].id,
               (enum ui_tile_look)keys[i].look, keys[i].col, 0);
    }

    lv_obj_t *fttl = ui_text(ui.ov, &ui_font_semi_12, UI_DIM, "TG FRANCE / MONDE");
    lv_obj_set_pos(fttl, 332, 44);
    for (int i = 0; i < FAV_ROWS; i++) {
        ui.kp_fav_btn[i] = kp_btn(ui.ov, 332, 62 + i * 36, 138, 32, "", KP_FAV0 + i,
                                  UI_TILE_NORMAL, UI_AMBER, &ui.kp_fav_lbl[i]);
    }
    kp_btn(ui.ov, 332, 208, 66, 28, "UP", KP_FAV_UP, UI_TILE_NORMAL, UI_CYAN, 0);
    kp_btn(ui.ov, 404, 208, 66, 28, "DN", KP_FAV_DN, UI_TILE_NORMAL, UI_CYAN, 0);
    refresh_fav_rows();
}

/* ------------------------------------------------------------ Main MMDVM Dashboard */

static void update_vu(int lvl)
{
    if (lvl < 0) lvl = 0;
    if (lvl > VU_SEGS) lvl = VU_SEGS;
    if (lvl == ui.last_vu)
        return;
    ui.last_vu = lvl;
    for (int i = 0; i < VU_SEGS; i++) {
        uint32_t col = 0x1A2230;
        if (i < lvl)
            col = i < 11 ? UI_GREEN : (i < 15 ? UI_AMBER : UI_RED);
        lv_obj_set_style_bg_color(ui.vu[i], ui_c(col), 0);
    }
}

static void refresh_main(void)
{
    struct dvgw_status s;
    struct wifi_status ws;
    struct dvgw_entry e;
    struct dvgw_lh lhr[LH_ROWS];
    char t[80];
    int n = dvgw_count();

    if (!ui.root)
        return;
    if (ui.sel < 0) ui.sel = 0;
    if (ui.sel >= n) ui.sel = n > 0 ? n - 1 : 0;

    dvgw_status_get(&s);
    wifi_status(&ws);

    int proto = DVGW_DMR;
    const char *name = "MMDVM";
    const char *host = "";
    char mod = 'C';
    uint32_t tg = 0;

    if (s.active_idx >= 0) {
        proto = s.proto;
        name = s.name;
        host = s.host;
        mod = s.module ? s.module : 'C';
        tg = s.tg;
        ui.sel = s.active_idx;
    } else if (dvgw_get(ui.sel, &e)) {
        proto = e.proto;
        name = e.name;
        host = e.host;
        mod = e.module ? e.module : 'C';
        tg = e.tg;
    }

    /* Header strip */
    uint32_t pc = proto_color(proto);
    ui_panel_style(ui.proto_box, 3, proto_bg(proto), proto_bg(proto), pc);
    lv_label_set_text(ui.proto_lbl, dvgw_proto_name(proto));
    lv_obj_set_style_text_color(ui.proto_lbl, ui_c(pc), 0);

    lv_label_set_text(ui.srv_lbl, name);
    if (proto == DVGW_DMR && s.hs_id)
        lv_snprintf(t, sizeof t, "ID %lu", (unsigned long)s.hs_id);
    else if (s.my_call[0])
        lv_snprintf(t, sizeof t, "%s", s.my_call);
    else
        lv_snprintf(t, sizeof t, "%s", ws.state == WIFI_CONNECTED ? ws.ssid : "Wi-Fi OFF");
    lv_label_set_text(ui.id_lbl, t);

    if (proto == DVGW_DMR)
        lv_snprintf(t, sizeof t, "TS%d", s.ts ? s.ts : 2);
    else if (proto == DVGW_YSF)
        lv_snprintf(t, sizeof t, "C4FM");
    else if (proto == DVGW_P25)
        lv_snprintf(t, sizeof t, "P25");
    else if (proto == DVGW_NXDN)
        lv_snprintf(t, sizeof t, "NXDN");
    else
        lv_snprintf(t, sizeof t, "MOD %c", mod);
    lv_label_set_text(ui.ts_lbl, t);

    uint32_t dot_col = s.tx_on ? UI_RED :
                       s.state == DVGW_CONNECTED ? UI_GREEN :
                       s.state == DVGW_ERROR ? UI_RED :
                       s.active_idx >= 0 ? UI_AMBER :
                       (ws.state == WIFI_CONNECTED ? UI_CYAN : UI_FAINT);
    lv_obj_set_style_bg_color(ui.dot, ui_c(dot_col), 0);

    /* Main VFO-replacement left side: giant TG or Reflector */
    if (proto == DVGW_DMR || proto == DVGW_P25 || proto == DVGW_NXDN) {
        lv_label_set_text(ui.tg_kind, "TALKGROUP (TOUCHE = CHANGER)");
        if (tg == 9990u)
            lv_snprintf(t, sizeof t, "PC 9990");
        else if (tg)
            lv_snprintf(t, sizeof t, "TG %lu", (unsigned long)tg);
        else
            lv_snprintf(t, sizeof t, "TG TOUS");
        lv_label_set_text(ui.tg_big, t);
    } else {
        lv_label_set_text(ui.tg_kind, "REFLECTEUR (MOLETTE MAIN)");
        lv_label_set_text(ui.tg_big, name);
    }

    if (s.tx_on) {
        lv_label_set_text(ui.tg_sub, "EMISSION RESEAU (0W RF)");
        lv_obj_set_style_text_color(ui.tg_sub, ui_c(UI_RED), 0);
    } else if (s.active_idx >= 0) {
        lv_snprintf(t, sizeof t, "%s - %s", dvgw_state_name(s.state),
                    s.msg[0] ? s.msg : host);
        lv_obj_set_style_text_color(ui.tg_sub, ui_c(s.state == DVGW_CONNECTED ? UI_CYAN :
                                                    s.state == DVGW_ERROR ? UI_RED : UI_AMBER), 0);
        lv_label_set_text(ui.tg_sub, t);
    } else if (ws.state == WIFI_CONNECTED) {
        lv_label_set_text(ui.tg_sub, "Pret - Appuyez CONN.");
        lv_obj_set_style_text_color(ui.tg_sub, ui_c(UI_DIM), 0);
    } else {
        lv_label_set_text(ui.tg_sub, "Wi-Fi inactif - Ouvrez WIFI");
        lv_obj_set_style_text_color(ui.tg_sub, ui_c(UI_AMBER), 0);
    }

    /* Right side: TX NET (0W RF) / Live RX QSO / Standby */
    if (s.tx_on) {
        uint32_t el = (xTaskGetTickCount() * portTICK_PERIOD_MS - s.tx_start_ms) / 1000u;
        ui_panel_style(ui.qso_box, 3, 0x521010, 0x661616, UI_RED);
        lv_label_set_text(ui.qso_lbl, "TX NET 0W RF");
        lv_obj_set_style_text_color(ui.qso_lbl, ui_c(UI_RED), 0);
        lv_snprintf(t, sizeof t, "%02lu:%02lu", (unsigned long)(el / 60u), (unsigned long)(el % 60u));
        lv_label_set_text(ui.qso_timer, t);
        lv_label_set_text(ui.caller_lbl, s.my_call[0] ? s.my_call : "TX MIC");
        lv_obj_set_style_text_color(ui.caller_lbl, ui_c(UI_RED), 0);
        lv_snprintf(t, sizeof t, "Micro -> %s (%lu pkts)", codec_name(proto), (unsigned long)s.tx_pkts);
        lv_label_set_text(ui.caller_meta, t);
        lv_label_set_text(ui.vu_lbl, "MIC");
    } else if (s.talking) {
        uint32_t el = (xTaskGetTickCount() * portTICK_PERIOD_MS - s.call_start_ms) / 1000u;
        ui_panel_style(ui.qso_box, 3, 0x104024, 0x134B2A, UI_GREEN);
        lv_snprintf(t, sizeof t, "LIVE %s", codec_name(proto));
        lv_label_set_text(ui.qso_lbl, t);
        lv_obj_set_style_text_color(ui.qso_lbl, ui_c(UI_GREEN), 0);
        lv_snprintf(t, sizeof t, "%02lu:%02lu", (unsigned long)(el / 60u), (unsigned long)(el % 60u));
        lv_label_set_text(ui.qso_timer, t);
        lv_label_set_text(ui.vu_lbl, "AF");

        struct ids_info info;
        if (s.src_id) {
            int r = ids_get(s.src_id, &info);
            if (r < 0)
                ids_want(s.src_id);
            if (r == 1 && info.callsign[0]) {
                lv_label_set_text(ui.caller_lbl, info.callsign);
                if (info.name[0] && info.city[0])
                    lv_snprintf(t, sizeof t, "%lu - %s (%s)", (unsigned long)s.src_id,
                                info.name, info.city);
                else if (info.name[0])
                    lv_snprintf(t, sizeof t, "%lu - %s", (unsigned long)s.src_id, info.name);
                else
                    lv_snprintf(t, sizeof t, "ID %lu -> %s", (unsigned long)s.src_id, s.target);
                lv_label_set_text(ui.caller_meta, t);
            } else {
                lv_label_set_text(ui.caller_lbl, s.talker[0] ? s.talker : "RX LIVE");
                lv_snprintf(t, sizeof t, "ID %lu -> %s", (unsigned long)s.src_id, s.target);
                lv_label_set_text(ui.caller_meta, t);
            }
        } else {
            lv_label_set_text(ui.caller_lbl, s.talker[0] ? s.talker : "RX LIVE");
            lv_snprintf(t, sizeof t, "-> %s (%lu tr.)", s.target[0] ? s.target : name,
                        (unsigned long)s.rx_frames);
            lv_label_set_text(ui.caller_meta, t);
        }
        lv_obj_set_style_text_color(ui.caller_lbl, ui_c(UI_GREEN), 0);
    } else {
        ui_panel_style(ui.qso_box, 3, 0x1A222E, 0x1F2836, UI_EDGE);
        lv_label_set_text(ui.qso_lbl, s.state == DVGW_CONNECTED ? "EN VEILLE" : "HORS LIGNE");
        lv_obj_set_style_text_color(ui.qso_lbl, ui_c(UI_DIM), 0);
        lv_label_set_text(ui.qso_timer, "--:--");
        lv_label_set_text(ui.caller_lbl, s.state == DVGW_CONNECTED ? "Attente trafic..." : "Deconnecte");
        lv_obj_set_style_text_color(ui.caller_lbl, ui_c(UI_DIM), 0);
        lv_label_set_text(ui.vu_lbl, "AF");
        if (s.state == DVGW_CONNECTED)
            lv_snprintf(t, sizeof t, "Pkts %lu - Trames %lu", (unsigned long)s.rx_pkts,
                        (unsigned long)s.rx_frames);
        else
            lv_snprintf(t, sizeof t, "%s", host[0] ? host : "Choisissez un reseau");
        lv_label_set_text(ui.caller_meta, t);
    }

    /* Last Heard 3 rows */
    int lhn = dvgw_lh_get(lhr, LH_ROWS);
    for (int i = 0; i < LH_ROWS; i++) {
        if (i >= lhn || !lhr[i].valid) {
            lv_obj_set_style_bg_opa(ui.lh_row[i], LV_OPA_TRANSP, 0);
            lv_label_set_text(ui.lh_call[i], i == 0 && lhn == 0 ? "-" : "");
            lv_label_set_text(ui.lh_info[i], i == 0 && lhn == 0 ? "Aucun appel entendu" : "");
            lv_label_set_text(ui.lh_tg[i], "");
            lv_label_set_text(ui.lh_dur[i], "");
            continue;
        }
        lv_obj_set_style_bg_opa(ui.lh_row[i], lhr[i].active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(ui.lh_row[i], ui_c(0x103320), 0);

        struct ids_info info;
        int got_id = 0;
        if (lhr[i].src_id) {
            int r = ids_get(lhr[i].src_id, &info);
            if (r < 0)
                ids_want(lhr[i].src_id);
            if (r == 1 && info.callsign[0])
                got_id = 1;
        }
        lv_label_set_text(ui.lh_call[i], got_id ? info.callsign : lhr[i].call);
        lv_obj_set_style_text_color(ui.lh_call[i], ui_c(lhr[i].active ? UI_GREEN : UI_CYAN), 0);

        if (got_id && info.name[0])
            lv_snprintf(t, sizeof t, "%s (%lu)", info.name, (unsigned long)lhr[i].src_id);
        else if (lhr[i].src_id)
            lv_snprintf(t, sizeof t, "ID %lu", (unsigned long)lhr[i].src_id);
        else
            lv_snprintf(t, sizeof t, "%s", dvgw_proto_name(lhr[i].proto));
        lv_label_set_text(ui.lh_info[i], t);

        lv_label_set_text(ui.lh_tg[i], lhr[i].target);
        lv_snprintf(t, sizeof t, "%u:%02u", (unsigned)(lhr[i].dur_s / 60u),
                    (unsigned)(lhr[i].dur_s % 60u));
        lv_label_set_text(ui.lh_dur[i], t);
    }

    /* Button 3: CONN. when disconnected, PTT TX (red when live!) when connected */
    if (s.active_idx < 0) {
        ui_tile_style(ui.ptt_btn, UI_TILE_NORMAL);
        lv_label_set_text(ui.ptt_lbl, "CONN.");
        lv_obj_set_style_text_color(ui.ptt_lbl, ui_c(UI_GREEN), 0);
    } else if (s.tx_on) {
        ui_panel_style(ui.ptt_btn, UI_TILE_RADIUS, 0x8A1818, 0xB82424, UI_RED);
        lv_label_set_text(ui.ptt_lbl, "STOP TX");
        lv_obj_set_style_text_color(ui.ptt_lbl, ui_c(UI_FG), 0);
    } else {
        ui_tile_style(ui.ptt_btn, UI_TILE_CYAN);
        lv_label_set_text(ui.ptt_lbl, "PTT TX");
        lv_obj_set_style_text_color(ui.ptt_lbl, ui_c(UI_FG), 0);
    }

    update_vu(s.tx_on ? voc_tx_audio_level() : (s.talking ? voc_audio_level() : 0));
}

static void on_softkey(lv_event_t *e)
{
    struct dvgw_status s;

    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_TG:
        open_keypad_overlay(0);
        break;
    case K_NET:
        open_network_overlay();
        break;
    case K_PTT:
        dvgw_status_get(&s);
        if (s.active_idx < 0) {
            dvgw_connect(ui.sel);
        } else if (s.state == DVGW_CONNECTED) {
            dvgw_tx_set(!s.tx_on);
        } else {
            dvgw_disconnect();
        }
        refresh_main();
        break;
    case K_WIFI:
        dvgw_tx_set(0);
        if (ui.open_wifi)
            ui.open_wifi();
        break;
    case K_RF:
        dvgw_tx_set(0);
        dvgw_disconnect();
        if (ui.exit_rf)
            ui.exit_rf();
        break;
    }
}

static lv_obj_t *softkey(lv_obj_t *p, int x, int w, const char *txt, int id,
                         enum ui_tile_look look, uint32_t col, lv_obj_t **out_l)
{
    lv_obj_t *b = ui_box(p, x, 211, w, 34), *l;

    ui_tile_style(b, look);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_softkey, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    l = ui_text(b, &ui_font_bold_16, col, txt);
    lv_obj_center(l);
    if (out_l)
        *out_l = l;
    return b;
}

void dvgw_ui_build(lv_obj_t *root, void (*exit_rf)(void), void (*open_wifi)(void))
{
    struct dvgw_status s;

    memset(&ui, 0, sizeof ui);
    ui.root = root;
    ui.exit_rf = exit_rf;
    ui.open_wifi = open_wifi;
    ui.last_seq = 0xFFFFFFFFu;
    ui.last_wifi = -1;
    ui.last_vu = -1;

    /* Strictly isolate MMDVM from RF immediately (even before connecting!) */
    dvgw_enter_mode();
    radio_net_tx_hook = dvgw_tx_set;

    dvgw_status_get(&s);
    if (s.active_idx >= 0)
        ui.sel = s.active_idx;

    /* 1. Network Header Strip (y=3..27) */
    lv_obj_t *hdr = ui_box(root, 6, 3, 468, 24);
    ui_panel_style(hdr, 4, UI_PANEL, UI_PANEL_HI, UI_EDGE);

    ui.proto_box = ui_box(hdr, 4, 3, 56, 18);
    lv_obj_add_flag(ui.proto_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ui.proto_box, on_softkey, LV_EVENT_CLICKED, (void *)(intptr_t)K_NET);
    ui.proto_lbl = ui_text(ui.proto_box, &ui_font_semi_12, UI_CYAN, "DMR");
    lv_obj_center(ui.proto_lbl);

    ui.srv_lbl = ui_text(hdr, &ui_font_semi_14, UI_FG, "");
    lv_obj_set_pos(ui.srv_lbl, 66, 4);
    lv_obj_set_width(ui.srv_lbl, 214);
    lv_label_set_long_mode(ui.srv_lbl, LV_LABEL_LONG_CLIP);

    ui.id_lbl = ui_text(hdr, &ui_font_semi_12, UI_DIM, "");
    lv_obj_set_pos(ui.id_lbl, 284, 5);
    lv_obj_set_width(ui.id_lbl, 108);
    lv_label_set_long_mode(ui.id_lbl, LV_LABEL_LONG_CLIP);

    ui.ts_box = ui_box(hdr, 396, 3, 48, 18);
    ui_panel_style(ui.ts_box, 3, 0x0D2230, 0x0D2230, 0x255873);
    ui.ts_lbl = ui_text(ui.ts_box, &ui_font_semi_12, UI_CYAN, "TS2");
    lv_obj_center(ui.ts_lbl);

    ui.dot = ui_box(hdr, 452, 7, 10, 10);
    lv_obj_set_style_radius(ui.dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ui.dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ui.dot, ui_c(UI_FAINT), 0);

    /* 2. Main VFO-replacement Card (y=31..115) */
    lv_obj_t *card = ui_box(root, 6, 31, 468, 84);
    ui_panel_style(card, 6, 0x0C1119, 0x131B28, UI_EDGE);

    lv_obj_t *left = ui_box(card, 0, 0, 244, 84);
    lv_obj_add_flag(left, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(left, on_softkey, LV_EVENT_CLICKED, (void *)(intptr_t)K_TG);
    lv_obj_set_style_border_side(left, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_width(left, 1, 0);
    lv_obj_set_style_border_color(left, ui_c(0x223044), 0);

    ui.tg_kind = ui_text(left, &ui_font_semi_10, UI_DIM, "TALKGROUP");
    lv_obj_set_pos(ui.tg_kind, 10, 6);

    ui.tg_big = ui_text(left, &ui_font_bold_28, UI_FG, "TG 20899");
    lv_obj_set_pos(ui.tg_big, 10, 22);
    lv_obj_set_width(ui.tg_big, 226);
    lv_label_set_long_mode(ui.tg_big, LV_LABEL_LONG_CLIP);

    ui.tg_sub = ui_text(left, &ui_font_semi_12, UI_CYAN, "");
    lv_obj_set_pos(ui.tg_sub, 10, 60);
    lv_obj_set_width(ui.tg_sub, 226);
    lv_label_set_long_mode(ui.tg_sub, LV_LABEL_LONG_CLIP);

    lv_obj_t *right = ui_box(card, 244, 0, 224, 84);

    ui.qso_box = ui_box(right, 8, 6, 126, 17);
    ui.qso_lbl = ui_text(ui.qso_box, &ui_font_semi_10, UI_DIM, "EN VEILLE");
    lv_obj_center(ui.qso_lbl);

    ui.qso_timer = ui_text(right, &ui_font_semi_12, UI_FG, "--:--");
    lv_obj_align(ui.qso_timer, LV_ALIGN_TOP_RIGHT, -10, 7);

    ui.caller_lbl = ui_text(right, &ui_font_bold_18, UI_GREEN, "Attente trafic...");
    lv_obj_set_pos(ui.caller_lbl, 8, 26);
    lv_obj_set_width(ui.caller_lbl, 208);
    lv_label_set_long_mode(ui.caller_lbl, LV_LABEL_LONG_CLIP);

    ui.caller_meta = ui_text(right, &ui_font_semi_12, UI_DIM, "");
    lv_obj_set_pos(ui.caller_meta, 8, 49);
    lv_obj_set_width(ui.caller_meta, 208);
    lv_label_set_long_mode(ui.caller_meta, LV_LABEL_LONG_CLIP);

    ui.vu_lbl = ui_text(right, &ui_font_semi_10, UI_DIM, "AF");
    lv_obj_set_pos(ui.vu_lbl, 8, 68);
    for (int i = 0; i < VU_SEGS; i++) {
        lv_obj_t *seg = ui_box(right, 30 + i * 10, 68, 8, 9);
        lv_obj_set_style_radius(seg, 1, 0);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(seg, ui_c(0x1A2230), 0);
        ui.vu[i] = seg;
    }

    /* 3. Last Heard Box (y=119..207) */
    lv_obj_t *lhb = ui_box(root, 6, 119, 468, 88);
    ui_panel_style(lhb, 5, 0x0F151F, 0x121925, 0x233144);

    lv_obj_t *h1 = ui_text(lhb, &ui_font_semi_10, UI_DIM, "DERNIERS ENTENDUS (LAST HEARD)");
    lv_obj_set_pos(h1, 8, 4);
    lv_obj_t *h2 = ui_text(lhb, &ui_font_semi_10, UI_DIM, "CIBLE");
    lv_obj_set_pos(h2, 326, 4);
    lv_obj_t *h3 = ui_text(lhb, &ui_font_semi_10, UI_DIM, "DUR");
    lv_obj_set_pos(h3, 428, 4);

    lv_obj_t *div = ui_box(lhb, 6, 17, 456, 1);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(div, ui_c(0x1E2A3B), 0);

    for (int i = 0; i < LH_ROWS; i++) {
        lv_obj_t *r = ui_box(lhb, 4, 20 + i * 22, 460, 20);
        lv_obj_set_style_radius(r, 3, 0);
        ui.lh_row[i] = r;

        ui.lh_call[i] = ui_text(r, &ui_font_semi_14, UI_CYAN, "");
        lv_obj_set_pos(ui.lh_call[i], 4, 2);
        lv_obj_set_width(ui.lh_call[i], 96);
        lv_label_set_long_mode(ui.lh_call[i], LV_LABEL_LONG_CLIP);

        ui.lh_info[i] = ui_text(r, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(ui.lh_info[i], 104, 3);
        lv_obj_set_width(ui.lh_info[i], 214);
        lv_label_set_long_mode(ui.lh_info[i], LV_LABEL_LONG_CLIP);

        ui.lh_tg[i] = ui_text(r, &ui_font_semi_12, UI_AMBER, "");
        lv_obj_set_pos(ui.lh_tg[i], 322, 3);
        lv_obj_set_width(ui.lh_tg[i], 96);
        lv_label_set_long_mode(ui.lh_tg[i], LV_LABEL_LONG_CLIP);

        ui.lh_dur[i] = ui_text(r, &ui_font_semi_12, UI_DIM, "");
        lv_obj_align(ui.lh_dur[i], LV_ALIGN_RIGHT_MID, -6, 0);
    }

    /* 4. Bottom 5 Softkeys */
    softkey(root, 6,   94, "TG / NUM", K_TG,   UI_TILE_CYAN,   UI_FG,    0);
    softkey(root, 105, 86, "RESEAU",   K_NET,  UI_TILE_NORMAL, UI_FG,    0);
    ui.ptt_btn = softkey(root, 196, 94, "PTT TX", K_PTT, UI_TILE_CYAN, UI_FG, &ui.ptt_lbl);
    softkey(root, 295, 76, "WIFI",     K_WIFI, UI_TILE_NORMAL, UI_FG,    0);
    softkey(root, 376, 98, "MODE RF",  K_RF,   UI_TILE_AMBER,  UI_FG,    0);

    refresh_main();
}

void dvgw_ui_update(void)
{
    struct dvgw_status s;
    struct wifi_status ws;
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;

    if (!ui.root)
        return;
    dvgw_status_get(&s);
    wifi_status(&ws);

    update_vu(s.tx_on ? voc_tx_audio_level() : (s.talking ? voc_audio_level() : 0));

    if (s.seq != ui.last_seq || (int)ws.state != ui.last_wifi ||
        ((s.talking || s.tx_on) && now - ui.last_tick >= 500u) ||
        (!s.talking && !s.tx_on && now - ui.last_tick >= 1500u)) {
        ui.last_seq = s.seq;
        ui.last_wifi = (int)ws.state;
        ui.last_tick = now;
        refresh_main();
        if (ui.ov_kind == OV_NETWORK)
            refresh_net_rows();
    }
}

void dvgw_ui_closed(void)
{
    dvgw_tx_set(0);
    radio_net_tx_hook = 0;
    dvgw_exit_mode();
    ui.root = 0;
    ui.ov = 0;
    ui.ov_kind = OV_NONE;
}

void dvgw_ui_dial(int steps)
{
    int n = dvgw_count();

    if (!ui.root || !steps || n <= 0 || ui.ov_kind != OV_NONE)
        return;
    ui.sel = (ui.sel + steps) % n;
    if (ui.sel < 0)
        ui.sel += n;
    dvgw_connect(ui.sel);
    refresh_main();
}

void dvgw_ui_push(void)
{
    if (!ui.root)
        return;
    if (ui.ov_kind == OV_NONE)
        open_keypad_overlay(0);
}

int dvgw_ui_back(void)
{
    if (ui.ov_kind != OV_NONE) {
        close_overlay();
        return 1;
    }
    return 0;
}
