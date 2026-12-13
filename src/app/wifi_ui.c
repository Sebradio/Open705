/* The WLAN SET page (wifi_ui.h): the Wi-Fi's switch, state and network,
 * the scan list and the keyboard for a name or a password. */
#include <stdint.h>

#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "theme.h"
#include "wifi.h"
#include "netcon.h"
#include "wifi_ui.h"

#define LBL_X   14
#define VAL_X   140
#define ROW_H   28
#define KEY_W   88
#define KEY_H   34
#define SIDE_X  (LV_HOR_RES - 10 - KEY_W)       /* SCAN, EDIT */
#define NET_H   34                              /* a row of the scan list */

enum { K_OFF, K_ON, K_SCAN, K_EDIT, K_SSID, K_RETURN, K_RESCAN, K_LIST_CLOSE };
enum kbd_for { KBD_NONE, KBD_SSID, KBD_PASS };

static struct {
    lv_obj_t *root;
    int top, h;
    lv_obj_t *k_off, *k_on, *status, *ssid, *pass, *ip, *mac, *con, *msg, *k_scan, *k_edit;
    lv_obj_t *list, *list_rows, *list_note;     /* the scan list, while open */
    lv_obj_t *kbd_panel, *kbd_ta;               /* the keyboard, while open */
    enum kbd_for kbd_for;
    char want_ssid[WIFI_SSID_MAX + 1];          /* the network the password is for */
    uint32_t changes;                           /* wifi_status's, as shown */
    int on_shown, list_shown;
    void (*exit)(void);
} w;

static void open_list(void);
static void close_list(void);
static void open_keyboard(enum kbd_for what, const char *title);
static void close_keyboard(void);

/* ------------------------------------------------------------ helpers */

static void on_key(lv_event_t *e);

static lv_obj_t *key(lv_obj_t *parent, int x, int y, int kw, int kh, int id, const char *name)
{
    lv_obj_t *k = ui_box(parent, x, y, kw, kh);

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_set_style_bg_color(k, ui_c(0x34445C), LV_STATE_PRESSED);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    if (*name)
        lv_obj_center(ui_text(k, &ui_font_bold_16, UI_FG, name));
    return k;
}

/* a row's dim label, and the label for its value */
static lv_obj_t *row(int i, const char *name)
{
    int y = w.top + 8 + i * ROW_H;
    lv_obj_t *l = ui_text(w.root, &ui_font_semi_14, UI_DIM, name);

    lv_obj_set_pos(l, LBL_X, y + 4);
    l = ui_text(w.root, &ui_font_bold_16, UI_FG, "");
    lv_obj_set_pos(l, VAL_X, y + 3);
    return l;
}

static void ip_text(char *t, int size, uint32_t ip)
{
    format(t, size, "%lu.%lu.%lu.%lu", ip >> 24 & 255, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
}

/* ------------------------------------------------------------ keys */

static void on_key(lv_event_t *e)
{
    struct wifi_status s;

    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_OFF:
        wifi_set_on(0);
        break;
    case K_ON:
        wifi_set_on(1);
        break;
    case K_SCAN:
        wifi_status(&s);
        if (!s.on) {
            menu_ui_note("Turn WLAN ON first");
            break;
        }
        wifi_scan();
        open_list();
        break;
    case K_RESCAN:
        wifi_scan();
        break;
    case K_EDIT:
        wifi_status(&s);
        if (!s.ssid[0]) {
            menu_ui_note("Choose a network first: SCAN");
            break;
        }
        format(w.want_ssid, sizeof w.want_ssid, "%s", s.ssid);
        open_keyboard(KBD_PASS, "Password (empty: an open network)");
        break;
    case K_SSID:
        open_keyboard(KBD_SSID, "Network name (SSID)");
        break;
    case K_LIST_CLOSE:
        close_list();
        break;
    default:
        if (w.exit)
            w.exit();
        break;
    }
}

/* ------------------------------------------------------------ the scan list */

static void on_net(lv_event_t *e)
{
    struct wifi_status s;
    int i = (int)(intptr_t)lv_event_get_user_data(e);

    wifi_status(&s);
    if (i >= s.scan_n)
        return;
    format(w.want_ssid, sizeof w.want_ssid, "%s", s.scan[i].ssid);
    close_list();
    if (s.scan[i].secure) {
        char t[64];

        format(t, sizeof t, "Password for %s", w.want_ssid);
        open_keyboard(KBD_PASS, t);
    } else {
        wifi_set_network(w.want_ssid, "");
    }
}

static void fill_list(const struct wifi_status *s)
{
    char t[24];

    lv_obj_clean(w.list_rows);
    lv_label_set_text(w.list_note, s->scanning ? "Scanning..." : s->scan_n > 0 ? ""
                      : s->scan_n == 0 ? "No network heard" : "");
    for (int i = 0; i < s->scan_n; i++) {
        lv_obj_t *r = ui_box(w.list_rows, 0, i * (NET_H + 4), lv_obj_get_width(w.list_rows) - 8, NET_H), *l;

        ui_tile_style(r, UI_TILE_NORMAL);
        lv_obj_set_style_bg_color(r, ui_c(0x34445C), LV_STATE_PRESSED);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, on_net, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        l = ui_text(r, &ui_font_bold_16, UI_FG, s->scan[i].ssid);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
        format(t, sizeof t, "%d dBm", s->scan[i].rssi);
        l = ui_text(r, &ui_font_semi_14, s->scan[i].rssi > -60 ? UI_GREEN : s->scan[i].rssi > -75
                    ? UI_FG : UI_DIM, t);
        lv_obj_align(l, LV_ALIGN_RIGHT_MID, -56, 0);
        l = ui_text(r, &ui_font_semi_14, UI_DIM, s->scan[i].secure ? "WPA" : "open");
        lv_obj_align(l, LV_ALIGN_RIGHT_MID, -10, 0);
    }
}

static void open_list(void)
{
    lv_obj_t *t;
    int ph = w.h - w.top - 8;

    if (w.list)
        return;
    w.list = ui_box(w.root, 6, w.top + 4, LV_HOR_RES - 12, ph);
    ui_panel_style(w.list, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    t = ui_text(w.list, &ui_font_bold_16, UI_FG, "Networks");
    lv_obj_set_pos(t, 10, 6);
    w.list_note = ui_text(w.list, &ui_font_semi_14, UI_AMBER, "");
    lv_obj_set_pos(w.list_note, 120, 8);
    w.list_rows = ui_box(w.list, 8, 32, LV_HOR_RES - 12 - 16 - KEY_W - 8, ph - 40);
    lv_obj_add_flag(w.list_rows, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(w.list_rows, LV_DIR_VER);
    key(w.list, LV_HOR_RES - 12 - KEY_W - 8, 32, KEY_W, KEY_H, K_RESCAN, "RESCAN");
    ui_return_icon(key(w.list, LV_HOR_RES - 12 - KEY_W - 8, ph - KEY_H - 8, KEY_W, KEY_H,
                       K_LIST_CLOSE, ""));
    w.list_shown = -1;                          /* filled at the next update */
    w.changes--;
}

static void close_list(void)
{
    if (w.list)
        lv_obj_delete_async(w.list);
    w.list = w.list_rows = w.list_note = 0;
}

/* ------------------------------------------------------------ the keyboard */

static void on_kbd(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    const char *text;

    if (c == LV_EVENT_CANCEL) {
        close_keyboard();
        return;
    }
    if (c != LV_EVENT_READY)
        return;
    text = lv_textarea_get_text(w.kbd_ta);
    if (w.kbd_for == KBD_SSID) {
        char t[64];

        if (!*text) {
            close_keyboard();
            return;
        }
        format(w.want_ssid, sizeof w.want_ssid, "%s", text);
        close_keyboard();
        format(t, sizeof t, "Password for %s (empty: open)", w.want_ssid);
        open_keyboard(KBD_PASS, t);
        return;
    }
    if (lv_strlen(text) && (lv_strlen(text) < 8 || lv_strlen(text) > WIFI_PASS_MAX)) {
        menu_ui_note("A WPA password has 8 to 63 characters");
        return;
    }
    wifi_set_network(w.want_ssid, text);
    close_keyboard();
}

static void open_keyboard(enum kbd_for what, const char *title)
{
    lv_obj_t *t, *kb;
    int ph = w.h - w.top - 4;

    close_keyboard();
    w.kbd_for = what;
    w.kbd_panel = ui_box(w.root, 0, w.top, LV_HOR_RES, ph);
    ui_panel_style(w.kbd_panel, 0, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    t = ui_text(w.kbd_panel, &ui_font_semi_14, UI_DIM, title);
    lv_obj_set_pos(t, 10, 4);
    w.kbd_ta = lv_textarea_create(w.kbd_panel);
    lv_textarea_set_one_line(w.kbd_ta, true);
    lv_textarea_set_max_length(w.kbd_ta, what == KBD_SSID ? WIFI_SSID_MAX : WIFI_PASS_MAX);
    lv_obj_set_style_text_font(w.kbd_ta, &ui_font_bold_16, 0);
    lv_obj_set_size(w.kbd_ta, LV_HOR_RES - 20, 36);
    lv_obj_set_pos(w.kbd_ta, 10, 24);
    kb = lv_keyboard_create(w.kbd_panel);
    lv_obj_set_size(kb, LV_HOR_RES, ph - 66);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, w.kbd_ta);
    lv_obj_add_event_cb(kb, on_kbd, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(kb, on_kbd, LV_EVENT_CANCEL, 0);
}

static void close_keyboard(void)
{
    if (w.kbd_panel)
        lv_obj_delete_async(w.kbd_panel);
    w.kbd_panel = w.kbd_ta = 0;
    w.kbd_for = KBD_NONE;
}

/* ------------------------------------------------------------ the page */

void wifi_ui_build(lv_obj_t *root, int top, void (*exit)(void))
{
    int ky;

    lv_obj_update_layout(root);
    w.h = lv_obj_get_height(root);
    w.root = root;
    w.top = top;
    w.exit = exit;
    w.list = w.kbd_panel = 0;
    w.kbd_for = KBD_NONE;
    ky = w.h - KEY_H - 4;

    row(0, "WLAN");
    w.k_off = key(root, VAL_X, top + 6, 64, 26, K_OFF, "OFF");
    w.k_on = key(root, VAL_X + 68, top + 6, 64, 26, K_ON, "ON");
    w.status = row(1, "Status");
    w.ssid = row(2, "SSID");
    /* the SSID's value is a key too: typing a hidden network's name */
    lv_obj_add_flag(w.ssid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(w.ssid, 8);
    lv_obj_add_event_cb(w.ssid, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)K_SSID);
    w.pass = row(3, "Password");
    w.ip = row(4, "IP Address");
    w.mac = row(5, "MAC Address");
    w.con = row(6, "Console");
    w.k_scan = key(root, SIDE_X, top + 8 + 2 * ROW_H - 4, KEY_W, 26, K_SCAN, "SCAN");
    w.k_edit = key(root, SIDE_X, top + 8 + 3 * ROW_H - 2, KEY_W, 26, K_EDIT, "EDIT");
    w.msg = ui_text(root, &ui_font_semi_14, UI_DIM, "");
    lv_obj_set_pos(w.msg, LBL_X, ky + 9);
    ui_return_icon(key(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky, UI_POPUP_RETURN_W, KEY_H,
                       K_RETURN, ""));
    w.on_shown = -1;
    w.list_shown = -1;
    w.changes = 0xFFFFFFFFu;                    /* the first update draws all */
    wifi_ui_update();
}

void wifi_ui_closed(void)
{
    w.root = w.list = w.kbd_panel = 0;
}

int wifi_ui_back(void)
{
    if (w.kbd_panel) {
        close_keyboard();
        return 1;
    }
    if (w.list) {
        close_list();
        return 1;
    }
    return 0;
}

void wifi_ui_update(void)
{
    static struct wifi_status s;                /* big (the scan): not on the stack */
    static const char *const names[] = {
        "Off", "Starting...", "On, no network chosen", "Joining...",
        "Joined, waiting for an address", "Connected", "Failed",
    };
    static const uint32_t colours[] = {
        UI_FAINT, UI_AMBER, UI_DIM, UI_AMBER, UI_AMBER, UI_GREEN, UI_RED,
    };
    char t[64];

    if (!w.root)
        return;
    wifi_status(&s);
    if (s.changes == w.changes)
        return;
    w.changes = s.changes;

    if (s.on != w.on_shown) {
        w.on_shown = s.on;
        ui_tile_style(w.k_off, s.on ? UI_TILE_NORMAL : UI_TILE_CYAN);
        ui_tile_style(w.k_on, s.on ? UI_TILE_CYAN : UI_TILE_NORMAL);
    }
    if (s.state == WIFI_CONNECTED && s.rssi)
        format(t, sizeof t, "%s  %d dBm", names[s.state], s.rssi);
    else
        format(t, sizeof t, "%s", names[s.state]);
    lv_label_set_text(w.status, t);
    lv_obj_set_style_text_color(w.status, ui_c(colours[s.state]), 0);
    lv_label_set_text(w.ssid, s.ssid[0] ? s.ssid : "none: SCAN, or touch here");
    lv_obj_set_style_text_color(w.ssid, ui_c(s.ssid[0] ? UI_FG : UI_DIM), 0);
    lv_label_set_text(w.pass, !s.ssid[0] ? "-" : s.have_pass ? "********" : "none (open)");
    if (s.ip) {
        ip_text(t, sizeof t, s.ip);
        lv_label_set_text_fmt(w.ip, "%s (DHCP)", t);
    } else {
        lv_label_set_text(w.ip, "-");
    }
    if (s.have_mac)
        lv_label_set_text_fmt(w.mac, "%02x:%02x:%02x:%02x:%02x:%02x", s.mac[0], s.mac[1],
                              s.mac[2], s.mac[3], s.mac[4], s.mac[5]);
    else
        lv_label_set_text(w.mac, "-");
    /* the command line on the network: where to reach it, who is in */
    if (!s.console_on) {
        lv_label_set_text(w.con, "off");
    } else if (s.console_client) {
        ip_text(t, sizeof t, s.console_client);
        lv_label_set_text_fmt(w.con, "port %d, %s in", NETCON_PORT, t);
    } else {
        lv_label_set_text_fmt(w.con, "port %d%s%s", NETCON_PORT,
                              s.console_has_pass ? ", password" : "",
                              s.console_listening ? "" : " (once connected)");
    }
    lv_obj_set_style_text_color(w.con, ui_c(s.console_client ? UI_GREEN : UI_FG), 0);
    lv_label_set_text(w.msg, s.msg);
    lv_obj_set_style_text_color(w.msg, ui_c(s.state == WIFI_FAILED ? UI_RED : UI_DIM), 0);

    if (w.list) {
        int key_now = s.scanning ? -2 : s.scan_n;

        if (key_now != w.list_shown) {          /* not on every change: the scroll stays */
            w.list_shown = key_now;
            fill_list(&s);
        }
    }
}
