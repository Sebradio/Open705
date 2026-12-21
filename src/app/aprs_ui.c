/* Full-screen APRS OpenStreetMap Map & Station Viewer (aprs_ui.h).
 *
 * Left (320x180): Offline OpenStreetMap RGB565 tiles read on demand from
 * \IC-705\MAP.BIN (map_sd.c) or dark tactical lat/lon grid fallback, with
 * live GPS marker + heard APRS station pins & callsigns drawn on top.
 * Right (148x180): GPS fix / RX-TX stats + 4 clickable recent stations.
 * Bottom bar: BALISE TX, Z-, Z+, GPS center, LISTE/CARTE toggle, Return. */
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "gps.h"
#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "theme.h"
#include "../modes/aprs.h"
#include "map_sd.h"
#include "aprs_ui.h"

enum { K_TX, K_ZM, K_ZP, K_GPS, K_SON, K_VIEW, K_RET };

#define MINI_ROWS 3
#define LIST_ROWS 7

static struct {
    lv_obj_t *root, *canvas, *sidebar, *list_box;
    lv_obj_t *gps_lbl, *stat_lbl, *view_lbl, *son_btn, *son_lbl;
    lv_obj_t *mini_btn[MINI_ROWS], *mini_lbl[MINI_ROWS];
    lv_obj_t *list_lbl[LIST_ROWS];
    void (*exit_cb)(void);
    int zoom;
    int32_t lat_e6, lon_e6;
    int list_mode;                      /* 0 = map + sidebar, 1 = full station list */
    int list_scroll;
    uint32_t last_map_seq;
    uint32_t last_aprs_seq;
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

    map_sd_get_info(&mi);
    if (gps.fix) {
        u.lat_e6 = gps.lat_e6;
        u.lon_e6 = gps.lon_e6;
    } else if (mi.ready) {
        u.lat_e6 = mi.center_lat_e6;
        u.lon_e6 = mi.center_lon_e6;
    } else {
        /* Default center: France (47.0 N, 2.0 E) */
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

    /* Outer dark ring + colored center dot */
    lv_draw_rect_dsc_init(&rd);
    rd.radius = LV_RADIUS_CIRCLE;
    rd.bg_opa = LV_OPA_COVER;
    rd.bg_color = ui_c(col);
    rd.border_width = 2;
    rd.border_color = ui_c(0x06090E);
    lv_area_t dot = { px - 5, py - 5, px + 5, py + 5 };
    lv_draw_rect(layer, &rd, &dot);

    if (label && label[0]) {
        /* Crisp dark pill behind callsign for readability over light OSM map tiles */
        int lw = (int)lv_strlen(label) * 7 + 8;
        int lx = px + 7;
        int ly = py - 8;
        if (lx + lw > MAP_VIEW_W - 2)
            lx = px - lw - 7;
        if (lx < 2) lx = 2;
        if (ly < 2) ly = 2;
        if (ly > MAP_VIEW_H - 16) ly = MAP_VIEW_H - 16;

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
    struct map_info mi;

    lv_obj_get_coords(lv_event_get_target(e), &a);
    map_latlon_to_world(u.zoom, 128, u.lat_e6, u.lon_e6, &cx, &cy);
    wx0 = cx - MAP_VIEW_W / 2;
    wy0 = cy - MAP_VIEW_H / 2;

    /* Subtle center crosshair */
    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = ui_c(0x506078);
    ld.width = 1;
    int mx = a.x1 + MAP_VIEW_W / 2, my = a.y1 + MAP_VIEW_H / 2;
    ld.p1.x = mx - 8; ld.p1.y = my; ld.p2.x = mx + 8; ld.p2.y = my;
    lv_draw_line(layer, &ld);
    ld.p1.x = mx; ld.p1.y = my - 8; ld.p2.x = mx; ld.p2.y = my + 8;
    lv_draw_line(layer, &ld);

    /* Plot heard APRS stations */
    int n = aprs_station_count();
    for (int i = n - 1; i >= 0; i--) {
        struct aprs_station st;
        if (!aprs_station_get(i, &st) || !st.has_pos)
            continue;
        int32_t sx, sy;
        map_latlon_to_world(u.zoom, 128, st.lat_e6, st.lon_e6, &sx, &sy);
        int px = (int)(sx - wx0), py = (int)(sy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < MAP_VIEW_H - 4)
            draw_pin(layer, a.x1 + px, a.y1 + py, i == 0 ? UI_AMBER : UI_GREEN, st.call);
    }

    /* Plot our live GPS fix */
    if (gps.fix) {
        int32_t gx, gy;
        map_latlon_to_world(u.zoom, 128, gps.lat_e6, gps.lon_e6, &gx, &gy);
        int px = (int)(gx - wx0), py = (int)(gy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < MAP_VIEW_H - 4)
            draw_pin(layer, a.x1 + px, a.y1 + py, UI_CYAN, "MOI");
    }

    /* Corner OSM / Zoom badge */
    map_sd_get_info(&mi);
    char tag[48];
    if (mi.ready && mi.last_tiles_hit > 0)
        lv_snprintf(tag, sizeof tag, "OSM Z%d  (%d tuiles)", u.zoom, (int)mi.n_tiles);
    else if (mi.ready)
        lv_snprintf(tag, sizeof tag, "Hors zone Z%d (Z%d..%d)", u.zoom, mi.min_zoom, mi.max_zoom);
    else
        lv_snprintf(tag, sizeof tag, "Grille Z%d - MAP.BIN via USB", u.zoom);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = 3;
    rd.bg_opa = LV_OPA_80;
    rd.bg_color = ui_c(0x06090E);
    lv_area_t ba = { a.x1 + 4, a.y2 - 18, a.x1 + 190, a.y2 - 3 };
    lv_draw_rect(layer, &rd, &ba);

    lv_draw_label_dsc_t td;
    lv_draw_label_dsc_init(&td);
    td.font = &ui_font_semi_12;
    td.color = ui_c(mi.ready && mi.last_tiles_hit > 0 ? UI_CYAN : UI_DIM);
    td.text = tag;
    lv_area_t ta = { a.x1 + 8, a.y2 - 17, a.x1 + 188, a.y2 - 4 };
    lv_draw_label(layer, &td, &ta);
}

/* Tap on map to pan toward tapped location */
static void on_map_tap(lv_event_t *e)
{
    lv_point_t p;
    lv_area_t a;
    int32_t cx, cy;

    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(lv_event_get_target(e), &a);
    int dx = (p.x - a.x1) - MAP_VIEW_W / 2;
    int dy = (p.y - a.y1) - MAP_VIEW_H / 2;
    map_latlon_to_world(u.zoom, 128, u.lat_e6, u.lon_e6, &cx, &cy);
    map_world_to_latlon(u.zoom, 128, cx + dx, cy + dy, &u.lat_e6, &u.lon_e6);
    request_redraw();
}

static void on_mini_station(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    struct aprs_station st;

    if (aprs_station_get(idx, &st) && st.has_pos) {
        u.lat_e6 = st.lat_e6;
        u.lon_e6 = st.lon_e6;
        request_redraw();
    }
}

static void refresh_lists(void)
{
    char t[72];
    int32_t ref_lat = gps.fix ? gps.lat_e6 : u.lat_e6;
    int32_t ref_lon = gps.fix ? gps.lon_e6 : u.lon_e6;
    int n = aprs_station_count();

    if (u.gps_lbl) {
        if (gps.fix) {
            int32_t ala = gps.lat_e6 >= 0 ? gps.lat_e6 : -gps.lat_e6;
            int32_t alo = gps.lon_e6 >= 0 ? gps.lon_e6 : -gps.lon_e6;
            lv_snprintf(t, sizeof t, "GPS %d.%03d%c\n%d.%03d%c (%dsat)",
                        (int)(ala / 1000000), (int)(ala / 1000 % 1000), gps.lat_e6 >= 0 ? 'N' : 'S',
                        (int)(alo / 1000000), (int)(alo / 1000 % 1000), gps.lon_e6 >= 0 ? 'E' : 'W',
                        gps.sats);
            lv_obj_set_style_text_color(u.gps_lbl, ui_c(UI_GREEN), 0);
        } else {
            lv_snprintf(t, sizeof t, "GPS: attente\n(%d sat)", gps.sats);
            lv_obj_set_style_text_color(u.gps_lbl, ui_c(UI_AMBER), 0);
        }
        lv_label_set_text(u.gps_lbl, t);
    }
    if (u.stat_lbl) {
        lv_snprintf(t, sizeof t, "RX:%lu  TX:%lu  Z%d",
                    (unsigned long)aprs_stats.rx_frames,
                    (unsigned long)aprs_stats.tx_beacons, u.zoom);
        lv_label_set_text(u.stat_lbl, t);
    }

    for (int i = 0; i < MINI_ROWS; i++) {
        struct aprs_station st;
        if (i < n && aprs_station_get(i, &st)) {
            if (st.has_pos) {
                int d10 = 0, brg = 0;
                map_dist_bearing(ref_lat, ref_lon, st.lat_e6, st.lon_e6, &d10, &brg);
                lv_snprintf(t, sizeof t, "%s\n%d.%dkm %03d", st.call, d10 / 10, d10 % 10, brg);
            } else {
                lv_snprintf(t, sizeof t, "%s\n(sans pos)", st.call);
            }
            lv_label_set_text(u.mini_lbl[i], t);
            lv_obj_remove_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (u.list_mode) {
        if (u.list_scroll > n - LIST_ROWS)
            u.list_scroll = n > LIST_ROWS ? n - LIST_ROWS : 0;
        if (u.list_scroll < 0)
            u.list_scroll = 0;
        for (int r = 0; r < LIST_ROWS; r++) {
            int idx = u.list_scroll + r;
            struct aprs_station st;
            if (n == 0 && r == 0) {
                lv_label_set_text(u.list_lbl[r], "Aucune station APRS recue (reglez 144.800 MHz en mode APRS)...");
                lv_obj_set_style_text_color(u.list_lbl[r], ui_c(UI_DIM), 0);
            } else if (idx < n && aprs_station_get(idx, &st)) {
                if (st.has_pos) {
                    int d10 = 0, brg = 0;
                    map_dist_bearing(ref_lat, ref_lon, st.lat_e6, st.lon_e6, &d10, &brg);
                    lv_snprintf(t, sizeof t, "%s  %d.%dk %03d  %s",
                                st.call, d10 / 10, d10 % 10, brg, st.comment);
                } else {
                    lv_snprintf(t, sizeof t, "%s  (msg)  %s", st.call, st.comment);
                }
                lv_label_set_text(u.list_lbl[r], t);
                lv_obj_set_style_text_color(u.list_lbl[r], ui_c(idx == 0 ? UI_AMBER : UI_FG), 0);
            } else {
                lv_label_set_text(u.list_lbl[r], "");
            }
        }
    }
}

static void sync_view_mode(void)
{
    if (!u.canvas)
        return;
    if (u.list_mode) {
        lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(u.view_lbl, "CARTE");
    } else {
        lv_obj_remove_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(u.view_lbl, "LISTE");
    }
    refresh_lists();
}

static void on_key(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);

    if (id == K_TX) {
        if (radio.mode != RADIO_APRS)
            radio_request(radio.hz ? radio.hz : 144800000u, RADIO_APRS);
        if (!radio_tx_possible()) {
            menu_ui_note_in("TX refuse (verifier My Call / Freq)", UI_RED);
            return;
        }
        radio_want_tx = 3;              /* 1 full APRS beacon (~0.8 s, stops automatically) */
        menu_ui_note("Emission balise APRS...");
    } else if (id == K_ZM) {
        if (u.zoom > 4) {
            u.zoom--;
            request_redraw();
        }
    } else if (id == K_ZP) {
        if (u.zoom < 15) {
            u.zoom++;
            request_redraw();
        }
    } else if (id == K_GPS) {
        center_best();
    } else if (id == K_SON) {
        aprs_audio_mon = !aprs_audio_mon;
        if (u.son_btn)
            ui_tile_style(u.son_btn, aprs_audio_mon ? UI_TILE_CYAN : UI_TILE_NORMAL);
        if (u.son_lbl)
            lv_label_set_text(u.son_lbl, aprs_audio_mon ? "SON ON" : "SON");
    } else if (id == K_VIEW) {
        u.list_mode = !u.list_mode;
        sync_view_mode();
    } else if (id == K_RET) {
        if (u.exit_cb)
            u.exit_cb();
    }
}

static lv_obj_t *make_btn(lv_obj_t *p, int x, int y, int w, int h, int id, const char *txt,
                          int style, lv_obj_t **out_lbl)
{
    lv_obj_t *b = ui_box(p, x, y, w, h), *l;

    ui_tile_style(b, style);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    l = ui_text(b, &ui_font_bold_16, UI_FG, txt);
    lv_obj_center(l);
    if (out_lbl)
        *out_lbl = l;
    return b;
}

void aprs_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void))
{
    int h, ky;

    lv_obj_update_layout(root);
    h = lv_obj_get_height(root);
    u.root = root;
    u.exit_cb = exit_cb;
    u.list_mode = 0;
    u.list_scroll = 0;
    u.last_map_seq = 0xFFFFFFFFu;
    u.last_aprs_seq = 0xFFFFFFFFu;

    if (!u.init_done) {
        u.zoom = 10;
        center_best();
        u.init_done = 1;
    } else {
        struct map_info mi;
        map_sd_get_info(&mi);
        clamp_zoom_to_map(&mi);
        request_redraw();
    }

    /* Left map canvas (320 x 180 RGB565) */
    u.canvas = lv_canvas_create(root);
    lv_canvas_set_buffer(u.canvas, map_canvas, MAP_VIEW_W, MAP_VIEW_H, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(u.canvas, 4, top + 4);
    lv_obj_set_style_border_width(u.canvas, 1, 0);
    lv_obj_set_style_border_color(u.canvas, ui_c(UI_EDGE), 0);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(u.canvas, on_map_draw, LV_EVENT_DRAW_MAIN_END, 0);
    lv_obj_add_event_cb(u.canvas, on_map_tap, LV_EVENT_SHORT_CLICKED, 0);

    /* Right sidebar (148 x 180) */
    u.sidebar = ui_box(root, 328, top + 4, 148, MAP_VIEW_H);
    ui_panel_style(u.sidebar, 4, 0x0A1018, 0x101824, UI_EDGE);

    u.gps_lbl = ui_text(u.sidebar, &ui_font_semi_12, UI_AMBER, "GPS: attente");
    lv_obj_set_pos(u.gps_lbl, 6, 4);

    u.stat_lbl = ui_text(u.sidebar, &ui_font_semi_12, UI_CYAN, "RX:0  TX:0");
    lv_obj_set_pos(u.stat_lbl, 6, 34);

    for (int i = 0; i < MINI_ROWS; i++) {
        lv_obj_t *b = ui_box(u.sidebar, 4, 54 + i * 40, 140, 36);
        ui_panel_style(b, 4, 0x131C28, 0x1A2535, UI_EDGE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, on_mini_station, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        u.mini_btn[i] = b;
        u.mini_lbl[i] = ui_text(b, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.mini_lbl[i], 5, 3);
    }

    /* Full-width station list view (toggled by LISTE) */
    u.list_box = ui_box(root, 4, top + 4, 472, MAP_VIEW_H);
    ui_panel_style(u.list_box, 4, 0x0A1018, 0x101824, UI_EDGE);
    lv_obj_add_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
    for (int r = 0; r < LIST_ROWS; r++) {
        u.list_lbl[r] = ui_text(u.list_box, &ui_font_semi_14, UI_FG, "");
        lv_obj_set_pos(u.list_lbl[r], 8, 6 + r * 24);
        lv_obj_set_width(u.list_lbl[r], 456);
        lv_label_set_long_mode(u.list_lbl[r], LV_LABEL_LONG_CLIP);
    }

    /* Bottom control bar */
    ky = h - 36;
    make_btn(root, 4,   ky, 80, 32, K_TX,   "BALISE", UI_TILE_CYAN, 0);
    make_btn(root, 88,  ky, 38, 32, K_ZM,   "Z-",     UI_TILE_NORMAL, 0);
    make_btn(root, 130, ky, 38, 32, K_ZP,   "Z+",     UI_TILE_NORMAL, 0);
    make_btn(root, 172, ky, 52, 32, K_GPS,  "GPS",    UI_TILE_NORMAL, 0);
    u.son_btn = make_btn(root, 228, ky, 74, 32, K_SON, aprs_audio_mon ? "SON ON" : "SON",
                         aprs_audio_mon ? UI_TILE_CYAN : UI_TILE_NORMAL, &u.son_lbl);
    make_btn(root, 306, ky, 72, 32, K_VIEW, "LISTE",  UI_TILE_NORMAL, &u.view_lbl);
    ui_return_icon(make_btn(root, LV_HOR_RES - 8 - UI_POPUP_RETURN_W, ky,
                            UI_POPUP_RETURN_W, 32, K_RET, "", UI_TILE_NORMAL, 0));

    refresh_lists();
}

void aprs_ui_dial(int steps)
{
    if (!steps || !u.root)
        return;
    if (u.list_mode) {
        u.list_scroll += steps;
        refresh_lists();
    } else {
        int nz = u.zoom + (steps > 0 ? 1 : -1);
        if (nz < 4) nz = 4;
        if (nz > 15) nz = 15;
        if (nz != u.zoom) {
            u.zoom = nz;
            request_redraw();
            refresh_lists();
        }
    }
}

void aprs_ui_update(void)
{
    struct map_info mi;
    static TickType_t last_gps_upd;

    if (!u.root)
        return;
    map_sd_get_info(&mi);
    if (mi.ready && mi.n_tiles != u.last_map_tiles) {
        u.last_map_tiles = mi.n_tiles;
        int prev_z = u.zoom;
        clamp_zoom_to_map(&mi);
        if (u.zoom != prev_z)
            request_redraw();
    }
    if (mi.rendered_seq != u.last_map_seq) {
        u.last_map_seq = mi.rendered_seq;
        if (u.canvas)
            lv_obj_invalidate(u.canvas);
    }
    uint32_t aseq = aprs_seq();
    TickType_t now = xTaskGetTickCount();
    if (aseq != u.last_aprs_seq || now - last_gps_upd >= pdMS_TO_TICKS(1000)) {
        u.last_aprs_seq = aseq;
        last_gps_upd = now;
        refresh_lists();
        if (u.canvas && !u.list_mode)
            lv_obj_invalidate(u.canvas);
    }
}

void aprs_ui_closed(void)
{
    u.root = u.canvas = u.sidebar = u.list_box = 0;
    u.gps_lbl = u.stat_lbl = u.view_lbl = u.son_btn = u.son_lbl = 0;
    for (int i = 0; i < MINI_ROWS; i++)
        u.mini_btn[i] = u.mini_lbl[i] = 0;
    for (int i = 0; i < LIST_ROWS; i++)
        u.list_lbl[i] = 0;
}
