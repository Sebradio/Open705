/* Full-screen MeshCore Companion App UI (meshcore_ui.h).
 *
 * Official MeshCore-inspired 4-tab layout on the IC-705 480x272 touchscreen:
 *   Tab 0: MSGS     - scrollable 20-32 message journal (persisted to \IC-705\MCLOG.TXT),
 *                     filter All vs active channel, French AZERTY composer
 *   Tab 1: CANAUX   - clickable list of all available channels on the Heltec V3 (0..15)
 *                     with msg counts, + #CANAL (AZERTY SHA-256), + PRIVE (128-bit key), SUPPR
 *   Tab 2: PROCHES  - official 0-hop Node Discovery (CTL 0x80 -> PUSH 0x8E with RSSI &
 *                     RX/TX SNR) + toggle to full scrollable Contacts directory (up to 64)
 *   Tab 3: CARTE    - offline OSM MAP.BIN with Heltec V3 + nodes + tactile '-' / '+' zoom */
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

enum {
    V_MSGS   = 0,
    V_CHANS  = 1,
    V_NEARBY = 2,
    V_MAP    = 3,
};

enum {
    K_TAB0 = 0, K_TAB1, K_TAB2, K_TAB3,
    K_CNX, K_IP, K_ACT0, K_ACT1, K_ACT2, K_ACT3, K_RET,
    K_UP, K_DN, K_ZM, K_ZP,
};

#define ROW_COUNT  5
#define MINI_ROWS  3
#define BODY_H     142

static struct {
    lv_obj_t *root, *bar_lbl, *list_box, *sub_lbl, *canvas, *sidebar;
    lv_obj_t *tab_btn[4], *tab_lbl[4];
    lv_obj_t *cnx_btn, *cnx_lbl;
    lv_obj_t *act_btn[4], *act_lbl[4];
    lv_obj_t *up_btn, *dn_btn, *zm_btn, *zp_btn;
    lv_obj_t *row_btn[ROW_COUNT], *row_lbl[ROW_COUNT];
    lv_obj_t *side_hdr, *mini_btn[MINI_ROWS], *mini_lbl[MINI_ROWS];
    lv_obj_t *kbd_panel, *kbd_ta;
    int kbd_mode;                       /* 1=IP, 2=MSG, 3=ADD #CANAL, 4=ADD PRIVE */
    int top;
    void (*exit_cb)(void);
    int view;
    int msg_filter_ch;                  /* 0 = all channels, 1 = active channel only */
    int nearby_dir_mode;                /* 0 = 0-hop Proches, 1 = full Annuaire */
    int scroll[3];                      /* per-list scroll offsets (MSGS, CHANS, NEARBY) */
    int row_ref[ROW_COUNT];             /* channel idx or contact idx mapped to each visible row */
    int zoom;
    int32_t lat_e6, lon_e6;
    uint32_t last_mc_seq;
    uint32_t last_map_seq;
    uint16_t last_map_tiles;
    int last_disc_rem;
    int init_done;
} u;

static void refresh_all(void);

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

static void draw_pin(lv_layer_t *layer, int px, int py, int y_limit, uint32_t col, const char *label)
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
        if (ly > y_limit - 16) ly = y_limit - 16;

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
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < BODY_H - 4) {
            uint32_t col = c.type == MC_TYPE_REPEATER ? UI_AMBER : UI_GREEN;
            draw_pin(layer, a.x1 + px, a.y1 + py, a.y1 + BODY_H, col, c.name);
        }
    }

    meshcore_get_status(&s);
    if (s.self_has_pos || gps.fix) {
        int32_t la = s.self_has_pos ? s.self_lat_e6 : gps.lat_e6;
        int32_t lo = s.self_has_pos ? s.self_lon_e6 : gps.lon_e6;
        int32_t gx, gy;
        map_latlon_to_world(u.zoom, 128, la, lo, &gx, &gy);
        int px = (int)(gx - wx0), py = (int)(gy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < BODY_H - 4)
            draw_pin(layer, a.x1 + px, a.y1 + py, a.y1 + BODY_H, UI_CYAN,
                     s.self_name[0] ? s.self_name : "HELTEC");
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
    int dy = (pt.y - a.y1) - MAP_VIEW_H / 2;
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
    for (int i = 0; i < 4; i++)
        ui_tile_style(u.tab_btn[i], i == u.view ? UI_TILE_CYAN : UI_TILE_NORMAL);

    if (u.view == V_MAP) {
        lv_obj_add_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
        if (u.zm_btn) lv_obj_remove_flag(u.zm_btn, LV_OBJ_FLAG_HIDDEN);
        if (u.zp_btn) lv_obj_remove_flag(u.zp_btn, LV_OBJ_FLAG_HIDDEN);
        request_redraw();
    } else {
        lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
        if (u.zm_btn) lv_obj_add_flag(u.zm_btn, LV_OBJ_FLAG_HIDDEN);
        if (u.zp_btn) lv_obj_add_flag(u.zp_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_bottom_actions(const char *cname)
{
    char short_ch[14];
    lv_snprintf(short_ch, sizeof short_ch, "%.9s", cname);

    if (u.view == V_MSGS) {
        lv_label_set_text(u.act_lbl[0], u.msg_filter_ch ? short_ch : "Tous ch.");
        lv_label_set_text(u.act_lbl[1], "ENVOI");
        lv_label_set_text(u.act_lbl[2], "DECOUV");
        lv_label_set_text(u.act_lbl[3], "EFFAC");
        ui_tile_style(u.act_btn[0], u.msg_filter_ch ? UI_TILE_CYAN : UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[1], UI_TILE_CYAN);
        ui_tile_style(u.act_btn[2], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[3], UI_TILE_NORMAL);
    } else if (u.view == V_CHANS) {
        lv_label_set_text(u.act_lbl[0], "+ #CANAL");
        lv_label_set_text(u.act_lbl[1], "+ PRIVE");
        lv_label_set_text(u.act_lbl[2], "SUPPR");
        lv_label_set_text(u.act_lbl[3], "SYNC");
        ui_tile_style(u.act_btn[0], UI_TILE_CYAN);
        ui_tile_style(u.act_btn[1], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[2], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[3], UI_TILE_NORMAL);
    } else if (u.view == V_NEARBY) {
        lv_label_set_text(u.act_lbl[0], "DECOUVRIR");
        lv_label_set_text(u.act_lbl[1], u.nearby_dir_mode ? "PROCHES" : "ANNUAIRE");
        lv_label_set_text(u.act_lbl[2], "ADVERT");
        lv_label_set_text(u.act_lbl[3], "SYNC");
        ui_tile_style(u.act_btn[0], UI_TILE_CYAN);
        ui_tile_style(u.act_btn[1], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[2], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[3], UI_TILE_NORMAL);
    } else {
        lv_label_set_text(u.act_lbl[0], short_ch);
        lv_label_set_text(u.act_lbl[1], "ENVOI");
        lv_label_set_text(u.act_lbl[2], "DECOUV");
        lv_label_set_text(u.act_lbl[3], "CENTRER");
        ui_tile_style(u.act_btn[0], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[1], UI_TILE_CYAN);
        ui_tile_style(u.act_btn[2], UI_TILE_NORMAL);
        ui_tile_style(u.act_btn[3], UI_TILE_NORMAL);
    }
}

static void refresh_all(void)
{
    struct mc_status s;
    char cname[MC_NAME_MAX];
    int nm = meshcore_msg_count();
    int nch = meshcore_channel_count();
    int nnb = meshcore_nearby_count();
    int nc = meshcore_contact_count();
    int rem = meshcore_discover_remaining_s();

    meshcore_get_status(&s);
    meshcore_channel_name(s.active_ch, cname, sizeof cname);

    /* Top status strip: ALWAYS display real error/IP when not MC_CONNECTED */
    if (u.bar_lbl) {
        const char *st_txt = s.state == MC_CONNECTED ? "OK" :
                             s.state == MC_CONNECTING ? "..." :
                             s.state == MC_ERROR ? "ERR" : "OFF";
        uint32_t col = s.state == MC_CONNECTED ? UI_GREEN :
                       s.state == MC_ERROR ? UI_RED : UI_AMBER;
        lv_obj_set_style_text_color(u.bar_lbl, ui_c(col), 0);
        if (s.state == MC_CONNECTED && s.freq_hz && s.batt_mv) {
            lv_label_set_text_fmt(u.bar_lbl, "[OK] %s  %lu.%03lu SF%u  %u.%02uV  Ch:%d N:%d",
                                  s.self_name[0] ? s.self_name : s.host,
                                  (unsigned long)(s.freq_hz / 1000000u),
                                  (unsigned long)((s.freq_hz / 1000u) % 1000u),
                                  (unsigned)s.sf,
                                  (unsigned)(s.batt_mv / 1000u), (unsigned)((s.batt_mv / 10u) % 100u),
                                  nch, nc);
        } else if (s.state == MC_CONNECTED && s.freq_hz) {
            lv_label_set_text_fmt(u.bar_lbl, "[OK] %s  %lu.%03lu SF%u  Ch:%d N:%d",
                                  s.self_name[0] ? s.self_name : s.host,
                                  (unsigned long)(s.freq_hz / 1000000u),
                                  (unsigned long)((s.freq_hz / 1000u) % 1000u),
                                  (unsigned)s.sf, nch, nc);
        } else {
            lv_label_set_text_fmt(u.bar_lbl, "[%s] %s:%u  %s",
                                  st_txt, s.host, (unsigned)s.port, s.info);
        }
    }

    /* 4-tab live badges */
    lv_label_set_text_fmt(u.tab_lbl[V_MSGS], "MSGS (%d)", nm);
    lv_label_set_text_fmt(u.tab_lbl[V_CHANS], "CANAUX (%d)", nch);
    if (rem > 0)
        lv_label_set_text_fmt(u.tab_lbl[V_NEARBY], "SCAN %ds (%d)", rem, nnb);
    else if (u.nearby_dir_mode)
        lv_label_set_text_fmt(u.tab_lbl[V_NEARBY], "NOEUDS (%d)", nc);
    else
        lv_label_set_text_fmt(u.tab_lbl[V_NEARBY], "PROCHES (%d)", nnb);
    lv_label_set_text(u.tab_lbl[V_MAP], "CARTE");

    if (u.cnx_btn && u.cnx_lbl) {
        int active = s.auto_connect || s.state == MC_CONNECTED || s.state == MC_CONNECTING;
        ui_tile_style(u.cnx_btn, s.state == MC_CONNECTED ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_label_set_text(u.cnx_lbl, active ? "ON" : "OFF");
    }

    update_bottom_actions(cname);

    /* Map sidebar */
    if (u.side_hdr)
        lv_label_set_text_fmt(u.side_hdr, "Noeuds:%d  Ch:%d", nc, nch);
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
                lv_snprintf(line, sizeof line, "[%s] %.13s\n%d.%d km %d deg",
                            t, c.name, d10 / 10, d10 % 10, brg);
            } else {
                lv_snprintf(line, sizeof line, "[%s] %.13s\n%s",
                            t, c.name, c.has_pos ? "GPS OK" : "Sans GPS");
            }
            lv_label_set_text(u.mini_lbl[i], line);
            lv_obj_remove_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (u.view == V_MAP)
        return;

    /* Reset row mapping & visuals */
    for (int i = 0; i < ROW_COUNT; i++) {
        u.row_ref[i] = -1;
        lv_obj_set_style_bg_opa(u.row_btn[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(u.row_btn[i], 0, 0);
    }

    if (u.view == V_MSGS) {
        /* Build filtered message index list (up to MC_MAX_MSGS) */
        int idxs[MC_MAX_MSGS], total = 0;
        for (int i = 0; i < nm && total < MC_MAX_MSGS; i++) {
            struct mc_msg m;
            if (!meshcore_msg_get(i, &m)) continue;
            if (u.msg_filter_ch && (!m.is_channel || m.channel_idx != s.active_ch))
                continue;
            idxs[total++] = i;
        }
        int max_sc = total > ROW_COUNT ? total - ROW_COUNT : 0;
        if (u.scroll[V_MSGS] > max_sc) u.scroll[V_MSGS] = max_sc;
        if (u.scroll[V_MSGS] < 0) u.scroll[V_MSGS] = 0;
        int sc = u.scroll[V_MSGS];

        if (total > 0)
            lv_label_set_text_fmt(u.sub_lbl, "Journal (%s)  %d-%d / %d  [Envoi -> %s]",
                                  u.msg_filter_ch ? cname : "Tous",
                                  sc + 1, sc + ROW_COUNT < total ? sc + ROW_COUNT : total,
                                  total, cname);
        else
            lv_label_set_text_fmt(u.sub_lbl, "Journal (%s)  0 msg  [Envoi -> %s]",
                                  u.msg_filter_ch ? cname : "Tous", cname);

        for (int i = 0; i < ROW_COUNT; i++) {
            if (sc + i < total) {
                struct mc_msg m;
                meshcore_msg_get(idxs[sc + i], &m);
                char line[144], mch[MC_NAME_MAX];
                meshcore_channel_name(m.channel_idx, mch, sizeof mch);
                if (m.is_tx) {
                    lv_snprintf(line, sizeof line, "[TX %s] %s", mch, m.text);
                    lv_obj_set_style_text_color(u.row_lbl[i], ui_c(UI_CYAN), 0);
                } else if (m.is_channel) {
                    lv_snprintf(line, sizeof line, "[%s %+ddB] %s: %s",
                                mch, (int)(m.snr_x4 / 4), m.sender, m.text);
                    lv_obj_set_style_text_color(u.row_lbl[i], ui_c(i == 0 && sc == 0 ? UI_AMBER : UI_FG), 0);
                } else {
                    lv_snprintf(line, sizeof line, "[DM %+ddB] %s: %s",
                                (int)(m.snr_x4 / 4), m.sender, m.text);
                    lv_obj_set_style_text_color(u.row_lbl[i], ui_c(UI_GREEN), 0);
                }
                lv_label_set_text(u.row_lbl[i], line);
            } else {
                lv_label_set_text(u.row_lbl[i],
                                  i == 0 ? "Aucun message - ENVOI pour ecrire, CANAUX pour choisir un canal" : "");
                lv_obj_set_style_text_color(u.row_lbl[i], ui_c(UI_DIM), 0);
            }
        }
    } else if (u.view == V_CHANS) {
        int slots[MC_MAX_CHANNELS], total = 0;
        for (int i = 0; i < MC_MAX_CHANNELS; i++) {
            struct mc_channel ch;
            if (meshcore_channel_get(i, &ch) && ch.active)
                slots[total++] = i;
        }
        int max_sc = total > ROW_COUNT ? total - ROW_COUNT : 0;
        if (u.scroll[V_CHANS] > max_sc) u.scroll[V_CHANS] = max_sc;
        if (u.scroll[V_CHANS] < 0) u.scroll[V_CHANS] = 0;
        int sc = u.scroll[V_CHANS];

        struct mc_channel act_ch;
        char kprev[12] = "";
        if (meshcore_channel_get(s.active_ch, &act_ch) && act_ch.active) {
            static const char hx[] = "0123456789abcdef";
            for (int k = 0; k < 4; k++) {
                kprev[k * 2]     = hx[act_ch.secret[k] >> 4];
                kprev[k * 2 + 1] = hx[act_ch.secret[k] & 15];
            }
            kprev[8] = 0;
        }
        lv_label_set_text_fmt(u.sub_lbl, "Canaux Heltec (%d)  Actif: %s [%s..]  (Taper = choisir)",
                              total, cname, kprev);

        for (int i = 0; i < ROW_COUNT; i++) {
            if (sc + i < total) {
                struct mc_channel ch;
                int slot = slots[sc + i];
                meshcore_channel_get(slot, &ch);
                u.row_ref[i] = slot;
                int is_act = (slot == (int)s.active_ch);
                int mc = meshcore_channel_msg_count((uint8_t)slot);
                const char *kind = slot == 0 ? "Public" : (ch.name[0] == '#' ? "Hashtag" : "Prive");
                char line[128];
                lv_snprintf(line, sizeof line, "%s[%d] %-18.18s  %-7s  (%d msg)",
                            is_act ? "> " : "  ", slot, ch.name, kind, mc);
                lv_label_set_text(u.row_lbl[i], line);
                lv_obj_set_style_text_color(u.row_lbl[i], ui_c(is_act ? UI_CYAN : UI_FG), 0);
                if (is_act) {
                    lv_obj_set_style_bg_color(u.row_btn[i], ui_c(0x11273A), 0);
                    lv_obj_set_style_bg_opa(u.row_btn[i], LV_OPA_COVER, 0);
                    lv_obj_set_style_border_width(u.row_btn[i], 1, 0);
                    lv_obj_set_style_border_color(u.row_btn[i], ui_c(UI_CYAN), 0);
                }
            } else {
                lv_label_set_text(u.row_lbl[i],
                                  i == 0 ? "Aucun canal synchronise - cliquez SYNC" : "");
                lv_obj_set_style_text_color(u.row_lbl[i], ui_c(UI_DIM), 0);
            }
        }
    } else if (u.view == V_NEARBY) {
        if (!u.nearby_dir_mode) {
            int max_sc = nnb > ROW_COUNT ? nnb - ROW_COUNT : 0;
            if (u.scroll[V_NEARBY] > max_sc) u.scroll[V_NEARBY] = max_sc;
            if (u.scroll[V_NEARBY] < 0) u.scroll[V_NEARBY] = 0;
            int sc = u.scroll[V_NEARBY];

            if (rem > 0)
                lv_label_set_text_fmt(u.sub_lbl, "Scan 0-hop en cours (%ds)... %d proche(s) recu(s)",
                                      rem, nnb);
            else
                lv_label_set_text_fmt(u.sub_lbl, "Noeuds a portee directe (%d)  [DECOUVRIR = scan 0-hop]",
                                      nnb);

            for (int i = 0; i < ROW_COUNT; i++) {
                if (sc + i < nnb) {
                    struct mc_nearby nb;
                    meshcore_nearby_get(sc + i, &nb);
                    const char *t = nb.type == MC_TYPE_REPEATER ? "RELAIS" :
                                    nb.type == MC_TYPE_ROOM ? "SALON" :
                                    nb.type == MC_TYPE_SENSOR ? "CAPT" : "CHAT";
                    char line[128];
                    lv_snprintf(line, sizeof line, "[%s] %-16.16s  %ddBm  RX:%+ddB TX:%+ddB",
                                t, nb.name, (int)nb.rssi,
                                (int)(nb.snr_in_x4 / 4), (int)(nb.snr_out_x4 / 4));
                    lv_label_set_text(u.row_lbl[i], line);
                    lv_obj_set_style_text_color(u.row_lbl[i],
                                                ui_c(nb.type == MC_TYPE_REPEATER ? UI_AMBER : UI_GREEN), 0);
                } else {
                    lv_label_set_text(u.row_lbl[i],
                                      i == 0 ? (rem > 0 ? "Ecoute des reponses radio 868 MHz..."
                                                        : "Appuie sur DECOUVRIR (ou ANNUAIRE pour les 32+ contacts)")
                                             : "");
                    lv_obj_set_style_text_color(u.row_lbl[i], ui_c(UI_DIM), 0);
                }
            }
        } else {
            int max_sc = nc > ROW_COUNT ? nc - ROW_COUNT : 0;
            if (u.scroll[V_NEARBY] > max_sc) u.scroll[V_NEARBY] = max_sc;
            if (u.scroll[V_NEARBY] < 0) u.scroll[V_NEARBY] = 0;
            int sc = u.scroll[V_NEARBY];

            lv_label_set_text_fmt(u.sub_lbl, "Annuaire MeshCore (%d-%d / %d)  (Taper = voir sur Carte)",
                                  nc ? sc + 1 : 0,
                                  sc + ROW_COUNT < nc ? sc + ROW_COUNT : nc, nc);

            for (int i = 0; i < ROW_COUNT; i++) {
                if (sc + i < nc) {
                    struct mc_contact c;
                    meshcore_contact_get(sc + i, &c);
                    u.row_ref[i] = sc + i;
                    const char *t = c.type == MC_TYPE_REPEATER ? "RELAIS" :
                                    c.type == MC_TYPE_ROOM ? "SALON" :
                                    c.type == MC_TYPE_SENSOR ? "CAPT" : "CHAT";
                    char line[128];
                    if (c.has_pos)
                        lv_snprintf(line, sizeof line, "[%s] %-16.16s  %d.%03d%c %d.%03d%c",
                                    t, c.name,
                                    (int)((c.lat_e6 < 0 ? -c.lat_e6 : c.lat_e6) / 1000000),
                                    (int)((c.lat_e6 < 0 ? -c.lat_e6 : c.lat_e6) / 1000 % 1000),
                                    c.lat_e6 >= 0 ? 'N' : 'S',
                                    (int)((c.lon_e6 < 0 ? -c.lon_e6 : c.lon_e6) / 1000000),
                                    (int)((c.lon_e6 < 0 ? -c.lon_e6 : c.lon_e6) / 1000 % 1000),
                                    c.lon_e6 >= 0 ? 'E' : 'W');
                    else
                        lv_snprintf(line, sizeof line, "[%s] %-18.18s  (%02X%02X%02X)",
                                    t, c.name, c.pubkey[0], c.pubkey[1], c.pubkey[2]);
                    lv_label_set_text(u.row_lbl[i], line);
                    lv_obj_set_style_text_color(u.row_lbl[i],
                                                ui_c(c.type == MC_TYPE_REPEATER ? UI_AMBER : UI_FG), 0);
                } else {
                    lv_label_set_text(u.row_lbl[i], i == 0 ? "Aucun contact recu - cliquez SYNC" : "");
                    lv_obj_set_style_text_color(u.row_lbl[i], ui_c(UI_DIM), 0);
                }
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
            } else if (u.kbd_mode == 4) {
                char hex[36], note[96];
                int slot = meshcore_add_private_channel(txt, hex, sizeof hex);
                if (slot >= 0) {
                    lv_snprintf(note, sizeof note, "Prive [%d] cle: %.12s..", slot, hex);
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

static void open_kbd(int mode, const char *title, const char *initial)
{
    int ph = lv_obj_get_height(u.root) - u.top;
    if (ph < 180)
        ph = 224;

    close_kbd();
    u.kbd_mode = mode;

    u.kbd_panel = ui_box(u.root, 0, u.top, 480, ph);
    lv_obj_set_style_bg_color(u.kbd_panel, ui_c(0x060A10), 0);
    lv_obj_set_style_bg_opa(u.kbd_panel, LV_OPA_COVER, 0);

    lv_obj_t *lbl = ui_text(u.kbd_panel, &ui_font_semi_12, UI_CYAN, title);
    lv_obj_set_pos(lbl, 10, 2);

    u.kbd_ta = lv_textarea_create(u.kbd_panel);
    lv_obj_set_pos(u.kbd_ta, 10, 18);
    lv_obj_set_size(u.kbd_ta, 460, 30);
    lv_textarea_set_one_line(u.kbd_ta, true);
    lv_textarea_set_max_length(u.kbd_ta, mode == 1 ? 40 : (mode == 2 ? 100 : 28));
    if (initial)
        lv_textarea_set_text(u.kbd_ta, initial);

    lv_obj_t *kb = lv_keyboard_create(u.kbd_panel);
    lv_obj_set_size(kb, 480, ph - 52);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui_azerty_keyboard(kb);
    if (mode == 1)
        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_keyboard_set_textarea(kb, u.kbd_ta);
    lv_obj_add_event_cb(kb, on_kbd, LV_EVENT_READY, 0);
    lv_obj_add_event_cb(kb, on_kbd, LV_EVENT_CANCEL, 0);
}

static void on_row_click(lv_event_t *e)
{
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    if (r < 0 || r >= ROW_COUNT || u.row_ref[r] < 0)
        return;

    if (u.view == V_CHANS) {
        int slot = u.row_ref[r];
        char cname[MC_NAME_MAX], note[48];
        meshcore_set_active_channel(slot);
        meshcore_channel_name((uint8_t)slot, cname, sizeof cname);
        lv_snprintf(note, sizeof note, "Canal actif: %s", cname);
        menu_ui_note(note);
        refresh_all();
    } else if (u.view == V_NEARBY && u.nearby_dir_mode) {
        struct mc_contact c;
        if (meshcore_contact_get(u.row_ref[r], &c) && c.has_pos) {
            u.lat_e6 = c.lat_e6;
            u.lon_e6 = c.lon_e6;
            u.view = V_MAP;
            apply_view();
            refresh_all();
        }
    }
}

static void start_discovery(void)
{
    struct mc_status s;
    meshcore_get_status(&s);
    if (s.state != MC_CONNECTED) {
        menu_ui_note("Connecter Heltec V3 d'abord");
        return;
    }
    meshcore_discover();
    u.view = V_NEARBY;
    u.nearby_dir_mode = 0;
    u.scroll[V_NEARBY] = 0;
    apply_view();
    refresh_all();
    menu_ui_note("Scan 0-hop 868 MHz en cours...");
}

static void open_msg_composer(void)
{
    struct mc_status s;
    meshcore_get_status(&s);
    if (s.state != MC_CONNECTED) {
        menu_ui_note("Connecter Heltec V3 d'abord");
        return;
    }
    char cname[MC_NAME_MAX], hdr[64];
    meshcore_channel_name(s.active_ch, cname, sizeof cname);
    lv_snprintf(hdr, sizeof hdr, "Message sur %s (AZERTY)", cname);
    open_kbd(2, hdr, "");
}

static void on_btn(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);

    if (k >= K_TAB0 && k <= K_TAB3) {
        u.view = k - K_TAB0;
        apply_view();
        refresh_all();
        return;
    }
    if (k == K_RET) {
        close_kbd();
        if (u.exit_cb)
            u.exit_cb();
        return;
    }
    if (k == K_ZM) {
        if (u.zoom > 4) u.zoom--;
        request_redraw();
        return;
    }
    if (k == K_ZP) {
        if (u.zoom < 14) u.zoom++;
        request_redraw();
        return;
    }
    if (k == K_UP && u.view < V_MAP) {
        if (u.scroll[u.view] > 0) u.scroll[u.view]--;
        refresh_all();
        return;
    }
    if (k == K_DN && u.view < V_MAP) {
        u.scroll[u.view]++;
        refresh_all();
        return;
    }
    if (k == K_CNX) {
        struct mc_status s;
        meshcore_get_status(&s);
        int on = !s.auto_connect;
        meshcore_connect(on);
        menu_ui_note(on ? "Connexion MeshCore..." : "MeshCore arrete");
        refresh_all();
        return;
    }
    if (k == K_IP) {
        struct mc_status s;
        meshcore_get_status(&s);
        open_kbd(1, "IP Heltec V3 (TCP port 5000)", s.host);
        return;
    }

    /* Context-sensitive bottom actions (K_ACT0..K_ACT3) */
    if (u.view == V_MSGS) {
        if (k == K_ACT0) {
            u.msg_filter_ch = !u.msg_filter_ch;
            u.scroll[V_MSGS] = 0;
            refresh_all();
        } else if (k == K_ACT1) {
            open_msg_composer();
        } else if (k == K_ACT2) {
            start_discovery();
        } else if (k == K_ACT3) {
            meshcore_clear();
            u.scroll[V_MSGS] = 0;
            menu_ui_note("Journal efface");
            refresh_all();
        }
    } else if (u.view == V_CHANS) {
        if (k == K_ACT0) {
            open_kbd(3, "Ajouter canal #hashtag (AZERTY)", "#");
        } else if (k == K_ACT1) {
            open_kbd(4, "Creer canal prive (cle 128b auto)", "");
        } else if (k == K_ACT2) {
            int act = meshcore_active_channel();
            if (act <= 0) {
                menu_ui_note("Public (slot 0) protege");
            } else {
                meshcore_del_channel(act);
                menu_ui_note("Canal supprime");
                refresh_all();
            }
        } else if (k == K_ACT3) {
            meshcore_sync();
            menu_ui_note("Synchro canaux & contacts...");
        }
    } else if (u.view == V_NEARBY) {
        if (k == K_ACT0) {
            start_discovery();
        } else if (k == K_ACT1) {
            u.nearby_dir_mode = !u.nearby_dir_mode;
            u.scroll[V_NEARBY] = 0;
            refresh_all();
        } else if (k == K_ACT2) {
            meshcore_send_advert();
            menu_ui_note("Advert LoRa emis");
        } else if (k == K_ACT3) {
            meshcore_sync();
            menu_ui_note("Synchro contacts...");
        }
    } else if (u.view == V_MAP) {
        if (k == K_ACT0) {
            int next = meshcore_next_channel();
            char cname[MC_NAME_MAX], note[48];
            meshcore_channel_name((uint8_t)next, cname, sizeof cname);
            lv_snprintf(note, sizeof note, "Canal actif: %s", cname);
            menu_ui_note(note);
            refresh_all();
        } else if (k == K_ACT1) {
            open_msg_composer();
        } else if (k == K_ACT2) {
            start_discovery();
        } else if (k == K_ACT3) {
            center_best();
        }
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
    u.exit_cb = exit_cb;
    u.view = V_MSGS;
    u.scroll[0] = u.scroll[1] = u.scroll[2] = 0;
    map_sd_get_info(&mi);
    if (!u.init_done) {
        u.zoom = mi.ready ? mi.default_zoom : 10;
        u.init_done = 1;
        center_best();
    } else {
        clamp_zoom_to_map(&mi);
        request_redraw();
    }

    /* 1. Top live status strip */
    u.bar_lbl = ui_text(root, &ui_font_semi_12, UI_AMBER, "MeshCore Wi-Fi");
    lv_obj_set_pos(u.bar_lbl, 8, top + 0);
    lv_obj_set_width(u.bar_lbl, 464);
    lv_label_set_long_mode(u.bar_lbl, LV_LABEL_LONG_CLIP);

    /* 2. 4-Tab Bar (MSGS | CANAUX | PROCHES | CARTE) */
    int ty = top + 16;
    u.tab_btn[0] = make_btn(root,   4, ty, 114, 22, "MSGS (0)",    K_TAB0, UI_TILE_CYAN,   &u.tab_lbl[0]);
    u.tab_btn[1] = make_btn(root, 122, ty, 114, 22, "CANAUX (1)",  K_TAB1, UI_TILE_NORMAL, &u.tab_lbl[1]);
    u.tab_btn[2] = make_btn(root, 240, ty, 134, 22, "PROCHES (0)", K_TAB2, UI_TILE_NORMAL, &u.tab_lbl[2]);
    u.tab_btn[3] = make_btn(root, 378, ty,  98, 22, "CARTE",       K_TAB3, UI_TILE_NORMAL, &u.tab_lbl[3]);

    int body_y = top + 42;

    /* 3. List Panel (shared by MSGS, CANAUX, PROCHES/ANNUAIRE) */
    u.list_box = ui_box(root, 4, body_y, 472, BODY_H);
    ui_panel_style(u.list_box, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);

    u.sub_lbl = ui_text(u.list_box, &ui_font_semi_12, UI_CYAN, "");
    lv_obj_set_pos(u.sub_lbl, 8, 4);
    lv_obj_set_width(u.sub_lbl, 396);
    lv_label_set_long_mode(u.sub_lbl, LV_LABEL_LONG_CLIP);

    u.up_btn = make_btn(u.list_box, 408, 2, 28, 20, "^", K_UP, UI_TILE_NORMAL, 0);
    u.dn_btn = make_btn(u.list_box, 440, 2, 28, 20, "v", K_DN, UI_TILE_NORMAL, 0);

    for (int i = 0; i < ROW_COUNT; i++) {
        u.row_btn[i] = ui_box(u.list_box, 4, 25 + i * 23, 464, 21);
        lv_obj_set_style_radius(u.row_btn[i], 4, 0);
        lv_obj_set_style_bg_opa(u.row_btn[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(u.row_btn[i], 0, 0);
        lv_obj_add_flag(u.row_btn[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(u.row_btn[i], on_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        u.row_lbl[i] = ui_text(u.row_btn[i], &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.row_lbl[i], 4, 3);
        lv_obj_set_width(u.row_lbl[i], 456);
        lv_label_set_long_mode(u.row_lbl[i], LV_LABEL_LONG_CLIP);
    }

    /* 4. OSM Map view (hidden until V_MAP) */
    u.canvas = lv_canvas_create(root);
    lv_canvas_set_buffer(u.canvas, map_canvas, MAP_VIEW_W, MAP_VIEW_H, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(u.canvas, 4, body_y);
    lv_obj_set_size(u.canvas, MAP_VIEW_W, BODY_H);
    lv_obj_set_style_border_width(u.canvas, 1, 0);
    lv_obj_set_style_border_color(u.canvas, ui_c(UI_EDGE), 0);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(u.canvas, on_map_draw, LV_EVENT_DRAW_POST, 0);
    lv_obj_add_event_cb(u.canvas, on_map_click, LV_EVENT_CLICKED, 0);

    /* Floating tactile '-' / '+' zoom buttons in top-right corner of the map */
    u.zm_btn = make_btn(root, 4 + MAP_VIEW_W - 68, body_y + 4, 30, 26, "-", K_ZM, UI_TILE_NORMAL, 0);
    u.zp_btn = make_btn(root, 4 + MAP_VIEW_W - 34, body_y + 4, 30, 26, "+", K_ZP, UI_TILE_CYAN,   0);
    lv_obj_add_flag(u.zm_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(u.zp_btn, LV_OBJ_FLAG_HIDDEN);

    u.sidebar = ui_box(root, 328, body_y, 148, BODY_H);
    ui_panel_style(u.sidebar, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);

    u.side_hdr = ui_text(u.sidebar, &ui_font_semi_12, UI_CYAN, "Noeuds:0");
    lv_obj_set_pos(u.side_hdr, 6, 3);
    for (int i = 0; i < MINI_ROWS; i++) {
        u.mini_btn[i] = ui_box(u.sidebar, 4, 21 + i * 39, 140, 36);
        ui_tile_style(u.mini_btn[i], UI_TILE_NORMAL);
        lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(u.mini_btn[i], on_mini_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        u.mini_lbl[i] = ui_text(u.mini_btn[i], &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.mini_lbl[i], 4, 1);
        lv_obj_set_width(u.mini_lbl[i], 132);
        lv_label_set_long_mode(u.mini_lbl[i], LV_LABEL_LONG_CLIP);
    }

    /* 5. Contextual Bottom Action Bar (472 px) */
    int by = top + 188;
    u.cnx_btn    = make_btn(root,   4, by, 44, 32, "OFF",     K_CNX,  UI_TILE_NORMAL, &u.cnx_lbl);
    make_btn(root,                 52, by, 34, 32, "IP",      K_IP,   UI_TILE_NORMAL, 0);
    u.act_btn[0] = make_btn(root,  90, by, 76, 32, "Tous",    K_ACT0, UI_TILE_NORMAL, &u.act_lbl[0]);
    u.act_btn[1] = make_btn(root, 170, by, 76, 32, "ENVOI",   K_ACT1, UI_TILE_CYAN,   &u.act_lbl[1]);
    u.act_btn[2] = make_btn(root, 250, by, 72, 32, "DECOUV",  K_ACT2, UI_TILE_NORMAL, &u.act_lbl[2]);
    u.act_btn[3] = make_btn(root, 326, by, 72, 32, "EFFAC",   K_ACT3, UI_TILE_NORMAL, &u.act_lbl[3]);
    make_btn(root,                402, by, 74, 32, "Retour",  K_RET,  UI_TILE_NORMAL, 0);

    u.last_mc_seq = 0xFFFFFFFFu;
    u.last_map_seq = 0xFFFFFFFFu;
    u.last_map_tiles = mi.n_tiles;
    u.last_disc_rem = -1;
    apply_view();
    refresh_all();
}

void meshcore_ui_dial(int steps)
{
    if (!steps)
        return;
    if (u.view == V_MAP) {
        u.zoom += steps > 0 ? 1 : -1;
        if (u.zoom < 4) u.zoom = 4;
        if (u.zoom > 14) u.zoom = 14;
        request_redraw();
    } else if (u.view < V_MAP) {
        u.scroll[u.view] += steps > 0 ? 1 : -1;
        if (u.scroll[u.view] < 0) u.scroll[u.view] = 0;
        refresh_all();
    }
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
    int rem = meshcore_discover_remaining_s();
    uint32_t mseq = meshcore_seq();
    if (mseq != u.last_mc_seq || rem != u.last_disc_rem) {
        u.last_mc_seq = mseq;
        u.last_disc_rem = rem;
        refresh_all();
        if (u.view == V_MAP && u.canvas)
            lv_obj_invalidate(u.canvas);
    }
    if (u.view == V_MAP && mi.rendered_seq != u.last_map_seq) {
        u.last_map_seq = mi.rendered_seq;
        if (u.canvas)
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
    close_kbd();
    u.root = 0;
    u.canvas = 0;
    u.bar_lbl = 0;
    u.list_box = 0;
    u.sub_lbl = 0;
    u.sidebar = 0;
    u.zm_btn = 0;
    u.zp_btn = 0;
}
