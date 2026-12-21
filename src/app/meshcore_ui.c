/* Full-screen MeshCore Companion Wi-Fi Monitor, OSM Map & AZERTY TX UI (meshcore_ui.h).
 *
 * Views (cycled via VUE button):
 *   0: MSGS    - live multi-channel & direct messages with real channel names + SNR
 *   1: CARTE   - MAP.BIN tiles with Heltec V3 + MeshCore nodes + tactile '-' / '+' zoom
 *   2: NOEUDS  - discovered contacts / repeaters / rooms with distance & GPS
 *
 * Bottom actions:
 *   ON/OFF  : connect / disconnect TCP port 5000
 *   IP      : edit Heltec V3 IP address (saved to \IC-705\MESHCORE.CFG)
 *   CANAL   : tap = cycle active channels (0..7); long-press = add #hashtag channel (AZERTY)
 *   ENVOI   : compose & send message on active channel via French AZERTY keyboard
 *   DECOUV  : discover nearby nodes (0-hop + flood advert + full contacts/channels/batt sync)
 *   CARTE   : cycle MSGS / CARTE / NOEUDS
 *   Retour  : exit MeshCore screen */
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "entry.h"
#include "gps.h"
#include "lib.h"
#include "menu_ui.h"
#include "theme.h"
#include "wifi.h"
#include "meshcore.h"
#include "map_sd.h"
#include "meshcore_ui.h"

enum { K_CNX, K_IP, K_CH, K_SEND, K_DISC, K_VIEW, K_RET, K_ZM, K_ZP };
enum { V_MSGS = 0, V_MAP = 1, V_NODES = 2 };

#define LIST_ROWS 6
#define MINI_ROWS 3

static struct {
    lv_obj_t *root, *bar_lbl, *list_box, *canvas, *sidebar;
    lv_obj_t *cnx_btn, *cnx_lbl, *ch_lbl, *view_lbl;
    lv_obj_t *zm_btn, *zp_btn;
    lv_obj_t *list_lbl[LIST_ROWS];
    lv_obj_t *side_hdr, *mini_btn[MINI_ROWS], *mini_lbl[MINI_ROWS];
    lv_obj_t *kbd_panel, *kbd_ta;
    int kbd_mode;                       /* 1 = IP, 2 = MSG, 3 = ADD #CHANNEL */
    int ch_long_fired;
    int top;
    void (*exit_cb)(void);
    int view;
    int zoom;
    int32_t lat_e6, lon_e6;
    uint32_t last_mc_seq;
    uint32_t last_map_seq;
    uint16_t last_map_tiles;
    int init_done;
} u;

static void request_redraw(void)
{
    map_sd_request(u.zoom, u.lat_e6, u.lon_e6);
}

static void clamp_zoom_to_map(const struct map_info *mi)
{
    if (!mi->ready)
        return;
    if (u.zoom < mi->min_zoom || u.zoom > mi->max_zoom) {
        u.zoom = (mi->default_zoom >= mi->min_zoom && mi->default_zoom <= mi->max_zoom)
                 ? mi->default_zoom : mi->min_zoom;
    }
}

static void center_best(void)
{
    struct map_info mi;
    struct mc_status s;

    map_sd_get_info(&mi);
    meshcore_get_status(&s);
    if (s.self_has_pos) {
        u.lat_e6 = s.self_lat_e6;
        u.lon_e6 = s.self_lon_e6;
    } else if (gps.fix) {
        u.lat_e6 = gps.lat_e6;
        u.lon_e6 = gps.lon_e6;
    } else if (mi.ready) {
        u.lat_e6 = mi.center_lat_e6;
        u.lon_e6 = mi.center_lon_e6;
    } else {
        u.lat_e6 = 47000000;
        u.lon_e6 = 2000000;
    }
    clamp_zoom_to_map(&mi);
    request_redraw();
}

static void draw_pin(lv_layer_t *layer, int px, int py, uint32_t col, const char *label)
{
    lv_draw_rect_dsc_t rd;
    lv_draw_label_dsc_t td;

    lv_draw_rect_dsc_init(&rd);
    rd.radius = LV_RADIUS_CIRCLE;
    rd.bg_opa = LV_OPA_COVER;
    rd.bg_color = ui_c(col);
    rd.border_width = 2;
    rd.border_color = ui_c(0x06090E);
    lv_area_t dot = { px - 5, py - 5, px + 5, py + 5 };
    lv_draw_rect(layer, &rd, &dot);

    if (label && label[0]) {
        int lw = (int)lv_strlen(label) * 7 + 8;
        int lx = px + 7, ly = py - 8;
        if (lx + lw > MAP_VIEW_W - 2) lx = px - lw - 7;
        if (lx < 2) lx = 2;
        if (ly < 2) ly = 2;
        if (ly > 164 - 16) ly = 164 - 16;

        lv_draw_rect_dsc_init(&rd);
        rd.radius = 3;
        rd.bg_opa = LV_OPA_80;
        rd.bg_color = ui_c(0x06090E);
        rd.border_width = 1;
        rd.border_color = ui_c(col);
        lv_area_t bg = { lx, ly, lx + lw, ly + 15 };
        lv_draw_rect(layer, &rd, &bg);

        lv_draw_label_dsc_init(&td);
        td.font = &ui_font_semi_12;
        td.color = ui_c(UI_FG);
        td.text = label;
        lv_area_t ta = { lx + 4, ly + 1, lx + lw - 2, ly + 14 };
        lv_draw_label(layer, &td, &ta);
    }
}

static void on_map_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    int32_t cx, cy, wx0, wy0;
    struct mc_status s;
    struct map_info mi;

    lv_obj_get_coords(lv_event_get_target(e), &a);
    map_latlon_to_world(u.zoom, 128, u.lat_e6, u.lon_e6, &cx, &cy);
    wx0 = cx - MAP_VIEW_W / 2;
    wy0 = cy - MAP_VIEW_H / 2;

    int nc = meshcore_contact_count();
    for (int i = nc - 1; i >= 0; i--) {
        struct mc_contact c;
        if (!meshcore_contact_get(i, &c) || !c.has_pos)
            continue;
        int32_t sx, sy;
        map_latlon_to_world(u.zoom, 128, c.lat_e6, c.lon_e6, &sx, &sy);
        int px = (int)(sx - wx0), py = (int)(sy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < 162) {
            uint32_t col = c.type == MC_TYPE_REPEATER ? UI_AMBER : UI_GREEN;
            draw_pin(layer, a.x1 + px, a.y1 + py, col, c.name);
        }
    }

    meshcore_get_status(&s);
    if (s.self_has_pos || gps.fix) {
        int32_t la = s.self_has_pos ? s.self_lat_e6 : gps.lat_e6;
        int32_t lo = s.self_has_pos ? s.self_lon_e6 : gps.lon_e6;
        int32_t gx, gy;
        map_latlon_to_world(u.zoom, 128, la, lo, &gx, &gy);
        int px = (int)(gx - wx0), py = (int)(gy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < 162)
            draw_pin(layer, a.x1 + px, a.y1 + py, UI_CYAN, s.self_name[0] ? s.self_name : "HELTEC");
    }

    map_sd_get_info(&mi);
    char tag[48];
    if (mi.ready && mi.last_tiles_hit > 0)
        lv_snprintf(tag, sizeof tag, "MESHCORE OSM Z%d", u.zoom);
    else
        lv_snprintf(tag, sizeof tag, "MeshCore Z%d (MAP.BIN)", u.zoom);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = 3;
    rd.bg_opa = LV_OPA_80;
    rd.bg_color = ui_c(0x06090E);
    lv_area_t bg = { a.x1 + 4, a.y1 + 4, a.x1 + 170, a.y1 + 20 };
    lv_draw_rect(layer, &rd, &bg);

    lv_draw_label_dsc_t td;
    lv_draw_label_dsc_init(&td);
    td.font = &ui_font_semi_12;
    td.color = ui_c(UI_CYAN);
    td.text = tag;
    lv_area_t ta = { a.x1 + 8, a.y1 + 5, a.x1 + 168, a.y1 + 19 };
    lv_draw_label(layer, &td, &ta);
}

static void on_map_click(lv_event_t *e)
{
    lv_indev_t *ind = lv_indev_active();
    lv_point_t pt;
    lv_area_t a;
    int32_t cx, cy;

    if (!ind)
        return;
    lv_indev_get_point(ind, &pt);
    lv_obj_get_coords(lv_event_get_target(e), &a);
    int dx = (pt.x - a.x1) - MAP_VIEW_W / 2;
    int dy = (pt.y - a.y1) - 83;
    map_latlon_to_world(u.zoom, 128, u.lat_e6, u.lon_e6, &cx, &cy);
    map_world_to_latlon(u.zoom, 128, cx + dx, cy + dy, &u.lat_e6, &u.lon_e6);
    request_redraw();
}

static void on_mini_click(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    struct mc_contact c;

    if (meshcore_contact_get(idx, &c) && c.has_pos) {
        u.lat_e6 = c.lat_e6;
        u.lon_e6 = c.lon_e6;
        request_redraw();
    }
}

static void apply_view(void)
{
    if (u.view == V_MAP) {
        lv_obj_add_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
        if (u.zm_btn) lv_obj_remove_flag(u.zm_btn, LV_OBJ_FLAG_HIDDEN);
        if (u.zp_btn) lv_obj_remove_flag(u.zp_btn, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(u.view_lbl, "NOEUDS");
        request_redraw();
    } else {
        lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
        if (u.zm_btn) lv_obj_add_flag(u.zm_btn, LV_OBJ_FLAG_HIDDEN);
        if (u.zp_btn) lv_obj_add_flag(u.zp_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(u.view_lbl, u.view == V_MSGS ? "CARTE" : "MSGS");
    }
}

static void refresh_all(void)
{
    struct mc_status s;
    char cname[MC_NAME_MAX];

    meshcore_get_status(&s);
    meshcore_channel_name(s.active_ch, cname, sizeof cname);

    if (u.bar_lbl) {
        const char *st_txt = s.state == MC_CONNECTED ? "OK" :
                             s.state == MC_CONNECTING ? "..." :
                             s.state == MC_ERROR ? "ERR" : "OFF";
        uint32_t col = s.state == MC_CONNECTED ? UI_GREEN :
                       s.state == MC_ERROR ? UI_RED : UI_AMBER;
        lv_obj_set_style_text_color(u.bar_lbl, ui_c(col), 0);
        if (s.freq_hz && s.batt_mv)
            lv_label_set_text_fmt(u.bar_lbl, "[%s] %s  %lu.%03lu SF%u  %u.%02uV  Ch:%d N:%d",
                                  st_txt, s.self_name[0] ? s.self_name : s.host,
                                  (unsigned long)(s.freq_hz / 1000000u),
                                  (unsigned long)((s.freq_hz / 1000u) % 1000u),
                                  (unsigned)s.sf,
                                  (unsigned)(s.batt_mv / 1000u), (unsigned)((s.batt_mv / 10u) % 100u),
                                  meshcore_channel_count(), meshcore_contact_count());
        else if (s.freq_hz)
            lv_label_set_text_fmt(u.bar_lbl, "[%s] %s:%u  %s  %lu.%03lu SF%u  Ch:%d N:%d",
                                  st_txt, s.host, (unsigned)s.port,
                                  s.self_name[0] ? s.self_name : "Heltec",
                                  (unsigned long)(s.freq_hz / 1000000u),
                                  (unsigned long)((s.freq_hz / 1000u) % 1000u),
                                  (unsigned)s.sf, meshcore_channel_count(), meshcore_contact_count());
        else
            lv_label_set_text_fmt(u.bar_lbl, "[%s] %s:%u  %s",
                                  st_txt, s.host, (unsigned)s.port, s.info);
    }

    if (u.cnx_btn && u.cnx_lbl) {
        int active = (s.state == MC_CONNECTED || s.state == MC_CONNECTING);
        ui_tile_style(u.cnx_btn, active ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_label_set_text(u.cnx_lbl, active ? "ON" : "OFF");
    }

    if (u.ch_lbl) {
        char short_ch[14];
        lv_snprintf(short_ch, sizeof short_ch, "%.10s", cname);
        lv_label_set_text(u.ch_lbl, short_ch);
    }

    if (u.side_hdr)
        lv_label_set_text_fmt(u.side_hdr, "Noeuds:%d  Ch:%d",
                              meshcore_contact_count(), meshcore_channel_count());

    int nc = meshcore_contact_count();
    for (int i = 0; i < MINI_ROWS; i++) {
        struct mc_contact c;
        if (i < nc && meshcore_contact_get(i, &c)) {
            const char *t = c.type == MC_TYPE_REPEATER ? "REP" :
                            c.type == MC_TYPE_ROOM ? "ROM" : "CHT";
            char line[64];
            if (c.has_pos && (s.self_has_pos || gps.fix)) {
                int d10 = 0, brg = 0;
                map_dist_bearing(s.self_has_pos ? s.self_lat_e6 : gps.lat_e6,
                                 s.self_has_pos ? s.self_lon_e6 : gps.lon_e6,
                                 c.lat_e6, c.lon_e6, &d10, &brg);
                lv_snprintf(line, sizeof line, "[%s] %.14s\n%d.%d km %d deg",
                            t, c.name, d10 / 10, d10 % 10, brg);
            } else {
                lv_snprintf(line, sizeof line, "[%s] %.14s\n%s",
                            t, c.name, c.has_pos ? "GPS OK" : "Sans GPS");
            }
            lv_label_set_text(u.mini_lbl[i], line);
            lv_obj_remove_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (u.view == V_MSGS) {
        int nm = meshcore_msg_count();
        for (int i = 0; i < LIST_ROWS; i++) {
            struct mc_msg m;
            if (i < nm && meshcore_msg_get(i, &m)) {
                char line[144], mch[MC_NAME_MAX];
                meshcore_channel_name(m.channel_idx, mch, sizeof mch);
                if (m.is_tx) {
                    lv_snprintf(line, sizeof line, "[TX %s] %s", mch, m.text);
                    lv_obj_set_style_text_color(u.list_lbl[i], ui_c(UI_CYAN), 0);
                } else if (m.is_channel) {
                    lv_snprintf(line, sizeof line, "[%s %+ddB] %s: %s",
                                mch, (int)(m.snr_x4 / 4), m.sender, m.text);
                    lv_obj_set_style_text_color(u.list_lbl[i], ui_c(i == 0 ? UI_AMBER : UI_FG), 0);
                } else {
                    lv_snprintf(line, sizeof line, "[DM %+ddB] %s: %s",
                                (int)(m.snr_x4 / 4), m.sender, m.text);
                    lv_obj_set_style_text_color(u.list_lbl[i], ui_c(UI_GREEN), 0);
                }
                lv_label_set_text(u.list_lbl[i], line);
            } else {
                lv_label_set_text(u.list_lbl[i],
                                  i == 0 ? "Appui long sur CANAL pour ajouter un #canal - DECOUV pour scanner" : "");
                lv_obj_set_style_text_color(u.list_lbl[i], ui_c(UI_DIM), 0);
            }
        }
    } else if (u.view == V_NODES) {
        for (int i = 0; i < LIST_ROWS; i++) {
            struct mc_contact c;
            if (i < nc && meshcore_contact_get(i, &c)) {
                const char *t = c.type == MC_TYPE_REPEATER ? "RELAIS" :
                                c.type == MC_TYPE_ROOM ? "SALON" :
                                c.type == MC_TYPE_SENSOR ? "CAPTEUR" : "CHAT";
                char line[128];
                if (c.has_pos)
                    lv_snprintf(line, sizeof line, "[%s] %.16s  %d.%03d%c %d.%03d%c",
                                t, c.name,
                                (int)((c.lat_e6 < 0 ? -c.lat_e6 : c.lat_e6) / 1000000),
                                (int)((c.lat_e6 < 0 ? -c.lat_e6 : c.lat_e6) / 1000 % 1000),
                                c.lat_e6 >= 0 ? 'N' : 'S',
                                (int)((c.lon_e6 < 0 ? -c.lon_e6 : c.lon_e6) / 1000000),
                                (int)((c.lon_e6 < 0 ? -c.lon_e6 : c.lon_e6) / 1000 % 1000),
                                c.lon_e6 >= 0 ? 'E' : 'W');
                else
                    lv_snprintf(line, sizeof line, "[%s] %s  (%02X%02X%02X)",
                                t, c.name, c.pubkey[0], c.pubkey[1], c.pubkey[2]);
                lv_label_set_text(u.list_lbl[i], line);
                lv_obj_set_style_text_color(u.list_lbl[i],
                                            ui_c(c.type == MC_TYPE_REPEATER ? UI_AMBER : UI_FG), 0);
            } else {
                lv_label_set_text(u.list_lbl[i], i == 0 ? "Aucun noeud - appuie sur DECOUV pour decouvrir" : "");
                lv_obj_set_style_text_color(u.list_lbl[i], ui_c(UI_DIM), 0);
            }
        }
    }
}

static void close_kbd(void)
{
    if (u.kbd_panel) {
        lv_obj_delete(u.kbd_panel);
        u.kbd_panel = 0;
        u.kbd_ta = 0;
        u.kbd_mode = 0;
    }
}

static void on_kbd(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY && u.kbd_ta) {
        const char *txt = lv_textarea_get_text(u.kbd_ta);
        if (txt && txt[0]) {
            if (u.kbd_mode == 1) {
                meshcore_set_target(txt, 5000);
                menu_ui_note("IP MeshCore enregistree");
            } else if (u.kbd_mode == 2) {
                char cname[MC_NAME_MAX], note[64];
                int ch = meshcore_active_channel();
                meshcore_channel_name((uint8_t)ch, cname, sizeof cname);
                meshcore_send_channel((uint8_t)ch, txt);
                lv_snprintf(note, sizeof note, "Envoye sur %s", cname);
                menu_ui_note(note);
            } else if (u.kbd_mode == 3) {
                int slot = meshcore_add_hashtag_channel(txt);
                if (slot >= 0) {
                    char cname[MC_NAME_MAX], note[64];
                    meshcore_channel_name((uint8_t)slot, cname, sizeof cname);
                    lv_snprintf(note, sizeof note, "Canal %s ajoute (slot %d)", cname, slot);
                    menu_ui_note(note);
                }
            }
        }
        close_kbd();
        refresh_all();
    } else if (code == LV_EVENT_CANCEL) {
        close_kbd();
    }
}

static void open_kbd(int mode, const char *title, const char *initial, int max_len)
{
    close_kbd();
    if (!u.root)
        return;
    int ph = LV_VER_RES - 23 - u.top;
    u.kbd_mode = mode;
    u.kbd_panel = ui_box(u.root, 0, u.top, LV_HOR_RES, ph);
    lv_obj_set_style_bg_opa(u.kbd_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(u.kbd_panel, ui_c(UI_BG0), 0);
    lv_obj_add_flag(u.kbd_panel, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *tl = ui_text(u.kbd_panel, &ui_font_semi_14, UI_CYAN, title);
    lv_obj_set_pos(tl, 10, 4);

    u.kbd_ta = lv_textarea_create(u.kbd_panel);
    lv_textarea_set_one_line(u.kbd_ta, true);
    lv_textarea_set_max_length(u.kbd_ta, (uint32_t)max_len);
    lv_textarea_set_text(u.kbd_ta, initial ? initial : "");
    lv_obj_set_style_text_font(u.kbd_ta, &ui_font_bold_16, 0);
    lv_obj_set_size(u.kbd_ta, LV_HOR_RES - 20, 34);
    lv_obj_set_pos(u.kbd_ta, 10, 22);

    lv_obj_t *kb = lv_keyboard_create(u.kbd_panel);
    lv_obj_set_size(kb, LV_HOR_RES, ph - 60);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui_azerty_keyboard(kb);
    if (mode == 1)
        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_keyboard_set_textarea(kb, u.kbd_ta);
    lv_obj_add_event_cb(kb, on_kbd, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(kb, on_kbd, LV_EVENT_CANCEL, 0);
}

static void on_ch_long(lv_event_t *e)
{
    (void)e;
    u.ch_long_fired = 1;
    open_kbd(3, "Ajouter canal #hashtag (AZERTY)", "#", 24);
}

static void on_btn(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    struct mc_status s;

    if (k == K_RET) {
        if (u.exit_cb)
            u.exit_cb();
        return;
    }
    if (k == K_ZM) {
        if (u.zoom > 4) { u.zoom--; request_redraw(); }
        return;
    }
    if (k == K_ZP) {
        if (u.zoom < 14) { u.zoom++; request_redraw(); }
        return;
    }
    meshcore_get_status(&s);
    if (k == K_CNX) {
        int active = (s.state == MC_CONNECTED || s.state == MC_CONNECTING);
        meshcore_connect(!active);
        refresh_all();
        return;
    }
    if (k == K_IP) {
        open_kbd(1, "IP Heltec V3 (port 5000)", s.host, MC_HOST_MAX - 1);
        return;
    }
    if (k == K_CH) {
        if (u.ch_long_fired) {
            u.ch_long_fired = 0;
            return;
        }
        int next = meshcore_next_channel();
        char cname[MC_NAME_MAX], note[64];
        meshcore_channel_name((uint8_t)next, cname, sizeof cname);
        lv_snprintf(note, sizeof note, "Canal actif: %s (%d/%d)", cname, next, meshcore_channel_count());
        menu_ui_note(note);
        refresh_all();
        return;
    }
    if (k == K_SEND) {
        if (s.state != MC_CONNECTED) {
            menu_ui_note_in("Connecter Heltec V3 d'abord", UI_AMBER);
            return;
        }
        char cname[MC_NAME_MAX], title[64];
        meshcore_channel_name(s.active_ch, cname, sizeof cname);
        lv_snprintf(title, sizeof title, "Message sur %s (AZERTY)", cname);
        open_kbd(2, title, "", 96);
        return;
    }
    if (k == K_DISC) {
        if (s.state != MC_CONNECTED) {
            menu_ui_note_in("Connecter Heltec V3 d'abord", UI_AMBER);
            return;
        }
        meshcore_discover();
        menu_ui_note("Decouverte noeuds proches...");
        return;
    }
    if (k == K_VIEW) {
        u.view = (u.view + 1) % 3;
        apply_view();
        refresh_all();
        return;
    }
}

static lv_obj_t *make_btn(lv_obj_t *parent, int x, int y, int w, int h,
                          const char *txt, int key, int style, lv_obj_t **out_lbl)
{
    lv_obj_t *b = ui_box(parent, x, y, w, h);
    ui_tile_style(b, style);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_btn, LV_EVENT_CLICKED, (void *)(intptr_t)key);
    lv_obj_t *l = ui_text(b, &ui_font_semi_12, UI_FG, txt);
    lv_obj_center(l);
    if (out_lbl)
        *out_lbl = l;
    return b;
}

void meshcore_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void))
{
    struct map_info mi;

    u.root = root;
    u.top = top;
    u.kbd_panel = 0;
    u.kbd_ta = 0;
    u.kbd_mode = 0;
    u.ch_long_fired = 0;
    u.exit_cb = exit_cb;
    u.view = V_MSGS;
    map_sd_get_info(&mi);
    if (!u.init_done) {
        u.zoom = mi.ready ? mi.default_zoom : 10;
        u.init_done = 1;
        center_best();
    } else {
        clamp_zoom_to_map(&mi);
        request_redraw();
    }

    /* Status strip under title bar */
    u.bar_lbl = ui_text(root, &ui_font_semi_12, UI_AMBER, "MeshCore Wi-Fi");
    lv_obj_set_pos(u.bar_lbl, 8, top + 2);
    lv_obj_set_width(u.bar_lbl, 464);
    lv_label_set_long_mode(u.bar_lbl, LV_LABEL_LONG_CLIP);

    int body_y = top + 18;
    int body_h = 166;

    /* Full-width messages / nodes list */
    u.list_box = ui_box(root, 4, body_y, 472, body_h);
    ui_panel_style(u.list_box, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    for (int i = 0; i < LIST_ROWS; i++) {
        u.list_lbl[i] = ui_text(u.list_box, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.list_lbl[i], 8, 5 + i * 26);
        lv_obj_set_width(u.list_lbl[i], 456);
        lv_label_set_long_mode(u.list_lbl[i], LV_LABEL_LONG_CLIP);
    }

    /* OSM Map view (hidden until V_MAP) */
    u.canvas = lv_canvas_create(root);
    lv_canvas_set_buffer(u.canvas, map_canvas, MAP_VIEW_W, MAP_VIEW_H, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(u.canvas, 4, body_y);
    lv_obj_set_size(u.canvas, MAP_VIEW_W, body_h);
    lv_obj_set_style_border_width(u.canvas, 1, 0);
    lv_obj_set_style_border_color(u.canvas, ui_c(UI_EDGE), 0);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(u.canvas, on_map_draw, LV_EVENT_DRAW_POST, 0);
    lv_obj_add_event_cb(u.canvas, on_map_click, LV_EVENT_CLICKED, 0);

    /* Tactile '-' / '+' zoom buttons floating in top-right corner of the map */
    u.zm_btn = make_btn(root, 4 + MAP_VIEW_W - 68, body_y + 4, 30, 26, "-", K_ZM, UI_TILE_NORMAL, 0);
    u.zp_btn = make_btn(root, 4 + MAP_VIEW_W - 34, body_y + 4, 30, 26, "+", K_ZP, UI_TILE_CYAN,   0);
    lv_obj_add_flag(u.zm_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(u.zp_btn, LV_OBJ_FLAG_HIDDEN);

    u.sidebar = ui_box(root, 328, body_y, 148, body_h);
    ui_panel_style(u.sidebar, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);

    u.side_hdr = ui_text(u.sidebar, &ui_font_semi_12, UI_CYAN, "Noeuds:0");
    lv_obj_set_pos(u.side_hdr, 6, 4);
    for (int i = 0; i < MINI_ROWS; i++) {
        u.mini_btn[i] = ui_box(u.sidebar, 4, 24 + i * 46, 140, 42);
        ui_tile_style(u.mini_btn[i], UI_TILE_NORMAL);
        lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(u.mini_btn[i], on_mini_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        u.mini_lbl[i] = ui_text(u.mini_btn[i], &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.mini_lbl[i], 4, 2);
        lv_obj_set_width(u.mini_lbl[i], 132);
        lv_label_set_long_mode(u.mini_lbl[i], LV_LABEL_LONG_CLIP);
    }

    /* Bottom bar (472 px across: OFF | IP | CANAL | ENVOI | DECOUV | CARTE | Retour) */
    int by = top + 188;
    u.cnx_btn = make_btn(root,   4, by, 42, 32, "OFF",    K_CNX,  UI_TILE_NORMAL, &u.cnx_lbl);
    make_btn(root,              50, by, 36, 32, "IP",     K_IP,   UI_TILE_NORMAL, 0);
    lv_obj_t *chb = make_btn(root, 90, by, 82, 32, "Public", K_CH, UI_TILE_NORMAL, &u.ch_lbl);
    lv_obj_add_event_cb(chb, on_ch_long, LV_EVENT_LONG_PRESSED, 0);
    make_btn(root,             176, by, 68, 32, "ENVOI",  K_SEND, UI_TILE_CYAN,   0);
    make_btn(root,             248, by, 72, 32, "DECOUV", K_DISC, UI_TILE_NORMAL, 0);
    make_btn(root,             324, by, 76, 32, "CARTE",  K_VIEW, UI_TILE_CYAN,   &u.view_lbl);
    make_btn(root,             404, by, 72, 32, "Retour", K_RET,  UI_TILE_NORMAL, 0);

    u.last_mc_seq = 0xFFFFFFFFu;
    u.last_map_seq = 0xFFFFFFFFu;
    u.last_map_tiles = mi.n_tiles;
    apply_view();
    refresh_all();
}

void meshcore_ui_dial(int steps)
{
    if (!steps || u.view != V_MAP)
        return;
    u.zoom += steps > 0 ? 1 : -1;
    if (u.zoom < 4) u.zoom = 4;
    if (u.zoom > 14) u.zoom = 14;
    request_redraw();
}

void meshcore_ui_update(void)
{
    struct map_info mi;
    if (!u.root)
        return;
    map_sd_get_info(&mi);
    if (mi.ready && mi.n_tiles != u.last_map_tiles) {
        u.last_map_tiles = mi.n_tiles;
        clamp_zoom_to_map(&mi);
        request_redraw();
    }
    if (mi.rendered_seq != u.last_map_seq) {
        u.last_map_seq = mi.rendered_seq;
        if (u.canvas && u.view == V_MAP)
            lv_obj_invalidate(u.canvas);
    }
    uint32_t mseq = meshcore_seq();
    if (mseq != u.last_mc_seq) {
        u.last_mc_seq = mseq;
        refresh_all();
        if (u.canvas && u.view == V_MAP)
            lv_obj_invalidate(u.canvas);
    }
}

int meshcore_ui_back(void)
{
    if (u.kbd_panel) {
        close_kbd();
        return 1;
    }
    return 0;
}

void meshcore_ui_closed(void)
{
    u.root = u.bar_lbl = u.list_box = u.canvas = u.sidebar = 0;
    u.cnx_btn = u.cnx_lbl = u.ch_lbl = u.view_lbl = u.side_hdr = 0;
    u.zm_btn = u.zp_btn = 0;
    u.kbd_panel = u.kbd_ta = 0;
    u.kbd_mode = 0;
}
