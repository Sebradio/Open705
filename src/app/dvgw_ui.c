/* MENU 2 -> DV GW page (dvgw_ui.h): Wi-Fi Digital Voice Network Monitor (QSO-One style).
 *
 *   [ Status box: Wi-Fi + Connected Reflector/TG + Live Caller & Frames ]
 *   [ 4-row scrollable preset list (\IC-705\DVGW.TXT) ]  [ UP ] [ DN ]
 *   [ CONNECTER / DECO ]          [ WIFI ]                [ RETOUR ]
 */
#include <stdint.h>
#include "dvgw.h"
#include "dvgw_ui.h"
#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "theme.h"
#include "wifi.h"

#define GW_ROWS 4

enum { K_UP = 1, K_DN, K_TOGGLE, K_WIFI, K_RETURN };

static struct {
    lv_obj_t *root;
    lv_obj_t *st_line, *rx_line;
    lv_obj_t *row[GW_ROWS], *row_proto[GW_ROWS], *row_name[GW_ROWS], *row_info[GW_ROWS];
    lv_obj_t *conn_btn, *conn_lbl;
    int sel, top;
    uint32_t last_seq;
    int last_wifi;
    void (*exit)(void);
    void (*open_wifi)(void);
} gw;

static uint32_t proto_color(int p)
{
    switch (p) {
    case DVGW_M17: return UI_CYAN;
    case DVGW_YSF: return UI_AMBER;
    case DVGW_DCS: return UI_GREEN;
    case DVGW_DMR: return 0x60A8FF;
    default:       return UI_DIM;
    }
}

static void clamp_sel(void)
{
    int n = dvgw_count();

    if (n <= 0) {
        gw.sel = gw.top = 0;
        return;
    }
    if (gw.sel < 0)
        gw.sel = 0;
    if (gw.sel >= n)
        gw.sel = n - 1;
    if (gw.sel < gw.top)
        gw.top = gw.sel;
    if (gw.sel >= gw.top + GW_ROWS)
        gw.top = gw.sel - GW_ROWS + 1;
    if (gw.top > n - GW_ROWS)
        gw.top = n > GW_ROWS ? n - GW_ROWS : 0;
    if (gw.top < 0)
        gw.top = 0;
}

static void refresh(void)
{
    struct dvgw_status s;
    struct wifi_status ws;
    char t[96];
    int n;

    if (!gw.root)
        return;
    clamp_sel();
    dvgw_status_get(&s);
    wifi_status(&ws);
    n = dvgw_count();

    /* Status line 1 */
    if (s.active_idx >= 0) {
        lv_snprintf(t, sizeof t, "%s: [%s] %s  (%s)",
                    dvgw_state_name(s.state), dvgw_proto_name(s.proto), s.name,
                    s.msg[0] ? s.msg : s.host);
        uint32_t col = s.state == DVGW_CONNECTED ? UI_GREEN :
                       s.state == DVGW_ERROR ? UI_RED : UI_AMBER;
        lv_obj_set_style_text_color(gw.st_line, ui_c(col), 0);
    } else if (ws.state == WIFI_CONNECTED) {
        lv_snprintf(t, sizeof t, "Wi-Fi OK (%s) - Pret (%d reseaux)", ws.ssid, n);
        lv_obj_set_style_text_color(gw.st_line, ui_c(UI_CYAN), 0);
    } else {
        lv_snprintf(t, sizeof t, "Wi-Fi inactif - Ouvrez WIFI pour vous connecter");
        lv_obj_set_style_text_color(gw.st_line, ui_c(UI_AMBER), 0);
    }
    lv_label_set_text(gw.st_line, t);

    /* Status line 2: live caller or selected host */
    if (s.active_idx >= 0 && (s.talking || s.talker[0])) {
        lv_snprintf(t, sizeof t, "%s %s -> %s  (%lu trames)",
                    s.talking ? "RX LIVE:" : "Dernier:",
                    s.talker[0] ? s.talker : "-", s.target[0] ? s.target : s.name,
                    (unsigned long)s.rx_frames);
        lv_obj_set_style_text_color(gw.rx_line, ui_c(s.talking ? UI_GREEN : UI_FG), 0);
    } else if (s.active_idx >= 0) {
        lv_snprintf(t, sizeof t, "Ecoute %s:%u  (pkts %lu)", s.host, (unsigned)s.port,
                    (unsigned long)s.rx_pkts);
        lv_obj_set_style_text_color(gw.rx_line, ui_c(UI_DIM), 0);
    } else {
        struct dvgw_entry e;
        if (dvgw_get(gw.sel, &e))
            lv_snprintf(t, sizeof t, "%s:%u  (DVGW.TXT sur carte SD)", e.host, (unsigned)e.port);
        else
            lv_snprintf(t, sizeof t, "Aucun reseau dans DVGW.TXT");
        lv_obj_set_style_text_color(gw.rx_line, ui_c(UI_DIM), 0);
    }
    lv_label_set_text(gw.rx_line, t);

    /* Preset rows */
    for (int i = 0; i < GW_ROWS; i++) {
        int idx = gw.top + i;
        struct dvgw_entry e;

        if (idx >= n || !dvgw_get(idx, &e)) {
            lv_obj_add_flag(gw.row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(gw.row[i], LV_OBJ_FLAG_HIDDEN);
        int is_act = (idx == s.active_idx);
        int is_sel = (idx == gw.sel);

        ui_panel_style(gw.row[i], 4,
                       is_act ? 0x102C22 : (is_sel ? UI_PANEL_HI : UI_PANEL),
                       is_act ? 0x163A2C : UI_PANEL,
                       is_act ? UI_GREEN : (is_sel ? UI_CYAN : UI_EDGE));
        lv_label_set_text(gw.row_proto[i], dvgw_proto_name(e.proto));
        lv_obj_set_style_text_color(gw.row_proto[i], ui_c(proto_color(e.proto)), 0);
        lv_label_set_text(gw.row_name[i], e.name);
        if (e.proto == DVGW_DMR && e.tg)
            lv_snprintf(t, sizeof t, "%sTG %lu", is_act ? "ON " : "", (unsigned long)e.tg);
        else if (e.proto == DVGW_M17 || e.proto == DVGW_DCS)
            lv_snprintf(t, sizeof t, "%sMod %c", is_act ? "ON " : "", e.module ? e.module : 'C');
        else
            lv_snprintf(t, sizeof t, "%s:%u", is_act ? "ON " : "", (unsigned)e.port);
        lv_label_set_text(gw.row_info[i], t);
        lv_obj_set_style_text_color(gw.row_info[i], ui_c(is_act ? UI_GREEN : UI_DIM), 0);
    }

    /* Connect / Disconnect button */
    int active_sel = (s.active_idx >= 0 && s.active_idx == gw.sel);
    ui_tile_style(gw.conn_btn, s.active_idx >= 0 ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_label_set_text(gw.conn_lbl, active_sel ? "DECONNECTER" :
                      (s.active_idx >= 0 ? "CHANGER RESEAU" : "CONNECTER"));
}

static void toggle_selected(void)
{
    struct dvgw_status s;
    struct wifi_status ws;

    dvgw_status_get(&s);
    if (s.active_idx == gw.sel) {
        dvgw_disconnect();
        return;
    }
    wifi_status(&ws);
    if (ws.state != WIFI_CONNECTED)
        menu_ui_note_in("Wi-Fi non connecte (att. reseau)", UI_AMBER);
    dvgw_connect(gw.sel);
}

static void on_row(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    int idx = gw.top + i;

    if (idx >= dvgw_count())
        return;
    if (gw.sel == idx)
        toggle_selected();
    else
        gw.sel = idx;
    refresh();
}

static void on_key(lv_event_t *e)
{
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_UP:
        gw.sel--;
        refresh();
        break;
    case K_DN:
        gw.sel++;
        refresh();
        break;
    case K_TOGGLE:
        toggle_selected();
        refresh();
        break;
    case K_WIFI:
        if (gw.open_wifi)
            gw.open_wifi();
        break;
    case K_RETURN:
        if (gw.exit)
            gw.exit();
        break;
    }
}

static lv_obj_t *btn(lv_obj_t *parent, int x, int y, int w, int h, const char *txt, int id,
                     lv_obj_t **out_lbl)
{
    lv_obj_t *k = ui_box(parent, x, y, w, h), *l;

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    l = ui_text(k, &ui_font_bold_16, UI_FG, txt);
    lv_obj_center(l);
    if (out_lbl)
        *out_lbl = l;
    return k;
}

void dvgw_ui_build(lv_obj_t *root, int top, void (*exit)(void), void (*open_wifi)(void))
{
    struct dvgw_status s;

    gw.root = root;
    gw.exit = exit;
    gw.open_wifi = open_wifi;
    dvgw_status_get(&s);
    if (s.active_idx >= 0)
        gw.sel = s.active_idx;
    gw.last_seq = 0xFFFFFFFFu;
    gw.last_wifi = -1;

    /* Status box */
    lv_obj_t *box = ui_box(root, 6, top + 4, 468, 46);
    ui_panel_style(box, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    gw.st_line = ui_text(box, &ui_font_bold_16, UI_CYAN, "");
    lv_obj_set_pos(gw.st_line, 8, 4);
    lv_obj_set_width(gw.st_line, 452);
    lv_label_set_long_mode(gw.st_line, LV_LABEL_LONG_CLIP);

    gw.rx_line = ui_text(box, &ui_font_semi_14, UI_DIM, "");
    lv_obj_set_pos(gw.rx_line, 8, 25);
    lv_obj_set_width(gw.rx_line, 452);
    lv_label_set_long_mode(gw.rx_line, LV_LABEL_LONG_CLIP);

    /* 4-row preset list (x=6..406, y=top+55..top+183, 31 px/row) */
    for (int i = 0; i < GW_ROWS; i++) {
        lv_obj_t *r = ui_box(root, 6, top + 55 + i * 32, 400, 29);

        ui_panel_style(r, 4, UI_PANEL, UI_PANEL_HI, UI_EDGE);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        gw.row[i] = r;

        gw.row_proto[i] = ui_text(r, &ui_font_semi_14, UI_CYAN, "");
        lv_obj_set_pos(gw.row_proto[i], 8, 6);

        gw.row_name[i] = ui_text(r, &ui_font_bold_16, UI_FG, "");
        lv_obj_set_pos(gw.row_name[i], 70, 5);
        lv_obj_set_width(gw.row_name[i], 226);
        lv_label_set_long_mode(gw.row_name[i], LV_LABEL_LONG_CLIP);

        gw.row_info[i] = ui_text(r, &ui_font_semi_14, UI_DIM, "");
        lv_obj_align(gw.row_info[i], LV_ALIGN_RIGHT_MID, -8, 0);
    }

    /* Scroll keys on the right */
    btn(root, 412, top + 55, 62, 60, "UP", K_UP, 0);
    btn(root, 412, top + 121, 62, 60, "DN", K_DN, 0);

    /* Bottom action bar */
    gw.conn_btn = btn(root, 6, top + 188, 224, 34, "CONNECTER", K_TOGGLE, &gw.conn_lbl);
    btn(root, 238, top + 188, 114, 34, "WIFI", K_WIFI, 0);
    btn(root, 360, top + 188, 114, 34, "RETOUR", K_RETURN, 0);

    refresh();
}

void dvgw_ui_update(void)
{
    struct dvgw_status s;
    struct wifi_status ws;

    if (!gw.root)
        return;
    dvgw_status_get(&s);
    wifi_status(&ws);
    if (s.seq != gw.last_seq || (int)ws.state != gw.last_wifi) {
        gw.last_seq = s.seq;
        gw.last_wifi = (int)ws.state;
        refresh();
    }
}

void dvgw_ui_closed(void)
{
    gw.root = 0;
}

void dvgw_ui_dial(int steps)
{
    if (!gw.root || !steps)
        return;
    gw.sel += steps;
    refresh();
}

void dvgw_ui_push(void)
{
    if (!gw.root)
        return;
    toggle_selected();
    refresh();
}
