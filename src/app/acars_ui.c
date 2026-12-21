/* Full-screen ACARS / VDL2 Aviation Monitor & OSM Map Viewer (acars_ui.h).
 *
 * Left (320x180): Offline OpenStreetMap tiles (MAP.BIN via map_sd.c) with
 * heard ACARS/VDL2 aircraft and ground station pins + our GPS fix.
 * Right (148x180): Active mode & frequency presets (EU ACARS / VDL2) +
 * recent aircraft clickable list (centers map).
 * Toggleable full-width message log view showing registration, flight,
 * ICAO hex, label, and clear-text message body. */
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "gps.h"
#include "lib.h"
#include "menu_ui.h"
#include "radio.h"
#include "theme.h"
#include "../modes/acars.h"
#include "../modes/vdl2.h"
#include "map_sd.h"
#include "acars_ui.h"

enum { K_MODE, K_FREQ, K_ZM, K_ZP, K_SON, K_VIEW, K_CLR, K_RET };

#define MINI_ROWS 3
#define LIST_ROWS 6

/* Common European ACARS (AM) and VDL2 (D8PSK) frequencies */
static const uint32_t acars_freqs[] = { 131725000u, 131525000u, 131825000u, 136900000u };
static const uint32_t vdl2_freqs[]  = { 136975000u, 136725000u, 136775000u, 136875000u };
#define N_AF ((int)(sizeof acars_freqs / sizeof acars_freqs[0]))
#define N_VF ((int)(sizeof vdl2_freqs  / sizeof vdl2_freqs[0]))

static struct {
    lv_obj_t *root, *canvas, *sidebar, *list_box;
    lv_obj_t *hdr_lbl, *stat_lbl, *view_lbl, *mode_lbl, *freq_lbl, *son_btn, *son_lbl;
    lv_obj_t *mini_btn[MINI_ROWS], *mini_lbl[MINI_ROWS];
    lv_obj_t *list_lbl[LIST_ROWS];
    void (*exit_cb)(void);
    int zoom;
    int32_t lat_e6, lon_e6;
    int list_mode;                      /* 0 = map + sidebar, 1 = full message list */
    int af_idx, vf_idx;
    uint32_t last_map_seq;
    uint32_t last_acars_seq;
    uint32_t last_vdl2_ok;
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
        int lx = px + 7;
        int ly = py - 8;
        if (lx + lw > MAP_VIEW_W - 2) lx = px - lw - 7;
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

    int n = acars_craft_count();
    for (int i = n - 1; i >= 0; i--) {
        struct acars_craft c;
        if (!acars_craft_get(i, &c) || !c.has_pos)
            continue;
        int32_t sx, sy;
        map_latlon_to_world(u.zoom, 128, c.lat_e6, c.lon_e6, &sx, &sy);
        int px = (int)(sx - wx0), py = (int)(sy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < MAP_VIEW_H - 4) {
            uint32_t col = c.src == AV_SRC_GSIF ? UI_CYAN : (i == 0 ? UI_AMBER : UI_GREEN);
            const char *lbl = c.flight[0] ? c.flight : c.id;
            draw_pin(layer, a.x1 + px, a.y1 + py, col, lbl);
        }
    }

    if (gps.fix) {
        int32_t gx, gy;
        map_latlon_to_world(u.zoom, 128, gps.lat_e6, gps.lon_e6, &gx, &gy);
        int px = (int)(gx - wx0), py = (int)(gy - wy0);
        if (px >= 4 && px < MAP_VIEW_W - 4 && py >= 4 && py < MAP_VIEW_H - 4)
            draw_pin(layer, a.x1 + px, a.y1 + py, UI_CYAN, "MOI");
    }

    map_sd_get_info(&mi);
    char tag[48];
    if (mi.ready && mi.last_tiles_hit > 0)
        lv_snprintf(tag, sizeof tag, "AVIATION OSM Z%d", u.zoom);
    else if (mi.ready)
        lv_snprintf(tag, sizeof tag, "Hors zone Z%d (Z%d..%d)", u.zoom, mi.min_zoom, mi.max_zoom);
    else
        lv_snprintf(tag, sizeof tag, "Grille Z%d - MAP.BIN via USB", u.zoom);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = 3;
    rd.bg_opa = LV_OPA_80;
    rd.bg_color = ui_c(0x06090E);
    lv_area_t bg = { a.x1 + 4, a.y1 + 4, a.x1 + 190, a.y1 + 20 };
    lv_draw_rect(layer, &rd, &bg);

    lv_draw_label_dsc_t td;
    lv_draw_label_dsc_init(&td);
    td.font = &ui_font_semi_12;
    td.color = ui_c(mi.ready && mi.last_tiles_hit > 0 ? UI_CYAN : UI_AMBER);
    td.text = tag;
    lv_area_t ta = { a.x1 + 8, a.y1 + 5, a.x1 + 188, a.y1 + 19 };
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
    struct acars_craft c;

    if (acars_craft_get(idx, &c) && c.has_pos) {
        u.lat_e6 = c.lat_e6;
        u.lon_e6 = c.lon_e6;
        request_redraw();
    }
}

static void refresh_controls(void)
{
    int is_vdl = (radio.mode == RADIO_VDL2);
    uint32_t hz = radio.hz;

    if (u.mode_lbl)
        lv_label_set_text(u.mode_lbl, is_vdl ? "VDL2" : "ACARS");
    if (u.freq_lbl)
        lv_label_set_text_fmt(u.freq_lbl, "%lu.%03lu",
                              (unsigned long)(hz / 1000000u),
                              (unsigned long)((hz / 1000u) % 1000u));
    if (u.son_btn && u.son_lbl) {
        int on = !is_vdl && acars_audio_mon;
        ui_tile_style(u.son_btn, on ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_label_set_text(u.son_lbl, is_vdl ? "IQ" : (on ? "SON+" : "SON"));
    }
}

static void refresh_lists(void)
{
    int is_vdl = (radio.mode == RADIO_VDL2);

    refresh_controls();
    if (u.hdr_lbl) {
        lv_label_set_text_fmt(u.hdr_lbl, "%s  %lu.%03lu MHz",
                              is_vdl ? "VDL2 D8PSK" : "ACARS AM",
                              (unsigned long)(radio.hz / 1000000u),
                              (unsigned long)((radio.hz / 1000u) % 1000u));
    }
    if (u.stat_lbl) {
        lv_label_set_text_fmt(u.stat_lbl, "AC:%lu  VDL:%lu  Av:%d",
                              (unsigned long)acars_stats.rx_frames,
                              (unsigned long)vdl2_stats.avlc_ok,
                              acars_craft_count());
    }

    int nc = acars_craft_count();
    for (int i = 0; i < MINI_ROWS; i++) {
        struct acars_craft c;
        if (i < nc && acars_craft_get(i, &c)) {
            char line[64];
            const char *tag = c.src == AV_SRC_VDL2 ? "V2" : (c.src == AV_SRC_GSIF ? "GS" : "AC");
            if (c.flight[0])
                lv_snprintf(line, sizeof line, "[%s] %s %s\n%s", tag, c.id, c.flight, c.last_label);
            else
                lv_snprintf(line, sizeof line, "[%s] %s (%s)\n%.18s", tag, c.id, c.last_label, c.last_text);
            lv_label_set_text(u.mini_lbl[i], line);
            lv_obj_remove_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    int nm = acars_msg_count();
    for (int i = 0; i < LIST_ROWS; i++) {
        struct acars_msg m;
        if (i < nm && acars_msg_get(i, &m)) {
            char line[136];
            const char *tag = m.src == AV_SRC_VDL2 ? "VDL2" : (m.src == AV_SRC_GSIF ? "GSIF" : "ACAR");
            char who[20];
            if (m.reg[0] && m.flight[0])
                lv_snprintf(who, sizeof who, "%s/%s", m.reg, m.flight);
            else if (m.reg[0])
                lv_snprintf(who, sizeof who, "%s", m.reg);
            else
                lv_snprintf(who, sizeof who, "%06lX", (unsigned long)m.icao);
            lv_snprintf(line, sizeof line, "[%s] %s (%s): %s", tag, who, m.label, m.text);
            lv_label_set_text(u.list_lbl[i], line);
            lv_obj_set_style_text_color(u.list_lbl[i], ui_c(i == 0 ? UI_AMBER : UI_FG), 0);
        } else {
            lv_label_set_text(u.list_lbl[i],
                              i == 0 ? "En attente de trames ACARS (131.725) ou VDL2 (136.975 MHz)..." : "");
            lv_obj_set_style_text_color(u.list_lbl[i], ui_c(UI_DIM), 0);
        }
    }
}

static void on_btn(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);

    if (k == K_RET) {
        if (u.exit_cb)
            u.exit_cb();
        return;
    }
    if (k == K_MODE) {
        if (radio.mode == RADIO_VDL2)
            radio_request(acars_freqs[u.af_idx], RADIO_ACARS);
        else
            radio_request(vdl2_freqs[u.vf_idx], RADIO_VDL2);
        refresh_controls();
        return;
    }
    if (k == K_FREQ) {
        if (radio.mode == RADIO_VDL2) {
            u.vf_idx = (u.vf_idx + 1) % N_VF;
            radio_request(vdl2_freqs[u.vf_idx], RADIO_VDL2);
        } else {
            u.af_idx = (u.af_idx + 1) % N_AF;
            radio_request(acars_freqs[u.af_idx], RADIO_ACARS);
        }
        refresh_controls();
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
    if (k == K_SON) {
        if (radio.mode != RADIO_VDL2) {
            acars_audio_mon = !acars_audio_mon;
            refresh_controls();
        }
        return;
    }
    if (k == K_VIEW) {
        u.list_mode = !u.list_mode;
        if (u.list_mode) {
            lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(u.view_lbl, "CARTE");
        } else {
            lv_obj_add_flag(u.list_box, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(u.view_lbl, "LISTE");
            request_redraw();
        }
        return;
    }
    if (k == K_CLR) {
        acars_clear();
        refresh_lists();
        if (u.canvas)
            lv_obj_invalidate(u.canvas);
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

void acars_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void))
{
    struct map_info mi;

    u.root = root;
    u.exit_cb = exit_cb;
    u.list_mode = 1;                    /* open directly on live message log (toggleable to CARTE) */
    map_sd_get_info(&mi);
    if (!u.init_done) {
        u.zoom = mi.ready ? mi.default_zoom : 8;
        u.init_done = 1;
        center_best();
    } else {
        clamp_zoom_to_map(&mi);
        request_redraw();
    }
    if (radio.mode != RADIO_ACARS && radio.mode != RADIO_VDL2)
        radio_request(acars_freqs[0], RADIO_ACARS);

    /* Left: OSM map canvas (hidden initially while in LISTE mode) */
    u.canvas = lv_canvas_create(root);
    lv_canvas_set_buffer(u.canvas, map_canvas, MAP_VIEW_W, MAP_VIEW_H, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(u.canvas, 4, top + 4);
    lv_obj_set_size(u.canvas, MAP_VIEW_W, MAP_VIEW_H);
    lv_obj_set_style_border_width(u.canvas, 1, 0);
    lv_obj_set_style_border_color(u.canvas, ui_c(UI_EDGE), 0);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(u.canvas, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(u.canvas, on_map_draw, LV_EVENT_DRAW_POST, 0);
    lv_obj_add_event_cb(u.canvas, on_map_click, LV_EVENT_CLICKED, 0);

    /* Right sidebar (map mode) */
    u.sidebar = ui_box(root, 328, top + 4, 148, MAP_VIEW_H);
    ui_panel_style(u.sidebar, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    lv_obj_add_flag(u.sidebar, LV_OBJ_FLAG_HIDDEN);

    u.hdr_lbl = ui_text(u.sidebar, &ui_font_semi_12, UI_CYAN, "ACARS AM");
    lv_obj_set_pos(u.hdr_lbl, 6, 4);
    lv_obj_set_width(u.hdr_lbl, 136);
    lv_label_set_long_mode(u.hdr_lbl, LV_LABEL_LONG_CLIP);

    u.stat_lbl = ui_text(u.sidebar, &ui_font_semi_12, UI_GREEN, "AC:0 VDL:0");
    lv_obj_set_pos(u.stat_lbl, 6, 20);
    lv_obj_set_width(u.stat_lbl, 136);
    lv_label_set_long_mode(u.stat_lbl, LV_LABEL_LONG_CLIP);

    for (int i = 0; i < MINI_ROWS; i++) {
        u.mini_btn[i] = ui_box(u.sidebar, 4, 38 + i * 44, 140, 40);
        ui_tile_style(u.mini_btn[i], UI_TILE_NORMAL);
        lv_obj_add_flag(u.mini_btn[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(u.mini_btn[i], on_mini_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        u.mini_lbl[i] = ui_text(u.mini_btn[i], &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.mini_lbl[i], 4, 2);
        lv_obj_set_width(u.mini_lbl[i], 132);
        lv_label_set_long_mode(u.mini_lbl[i], LV_LABEL_LONG_CLIP);
    }

    /* Full-width message log (default visible) */
    u.list_box = ui_box(root, 4, top + 4, 472, MAP_VIEW_H);
    ui_panel_style(u.list_box, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    for (int i = 0; i < LIST_ROWS; i++) {
        u.list_lbl[i] = ui_text(u.list_box, &ui_font_semi_12, UI_FG, "");
        lv_obj_set_pos(u.list_lbl[i], 8, 6 + i * 28);
        lv_obj_set_width(u.list_lbl[i], 456);
        lv_label_set_long_mode(u.list_lbl[i], LV_LABEL_LONG_CLIP);
    }

    /* Bottom bar (472 px across) */
    int by = top + 188;
    make_btn(root,   4, by, 58, 32, "ACARS",   K_MODE, UI_TILE_CYAN, &u.mode_lbl);
    make_btn(root,  66, by, 72, 32, "131.725", K_FREQ, UI_TILE_NORMAL, &u.freq_lbl);
    make_btn(root, 142, by, 34, 32, "Z-",      K_ZM,   UI_TILE_NORMAL, 0);
    make_btn(root, 180, by, 34, 32, "Z+",      K_ZP,   UI_TILE_NORMAL, 0);
    u.son_btn = make_btn(root, 218, by, 50, 32, "SON", K_SON, UI_TILE_NORMAL, &u.son_lbl);
    make_btn(root, 272, by, 62, 32, "CARTE",   K_VIEW, UI_TILE_CYAN, &u.view_lbl);
    make_btn(root, 338, by, 54, 32, "RAZ",     K_CLR,  UI_TILE_NORMAL, 0);
    make_btn(root, 396, by, 80, 32, "Retour",  K_RET,  UI_TILE_NORMAL, 0);

    u.last_map_seq = 0xFFFFFFFFu;
    u.last_acars_seq = 0xFFFFFFFFu;
    u.last_vdl2_ok = 0xFFFFFFFFu;
    u.last_map_tiles = mi.n_tiles;
    refresh_lists();
}

void acars_ui_dial(int steps)
{
    if (!steps || u.list_mode)
        return;
    u.zoom += steps > 0 ? 1 : -1;
    if (u.zoom < 4) u.zoom = 4;
    if (u.zoom > 14) u.zoom = 14;
    request_redraw();
}

void acars_ui_update(void)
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
        if (u.canvas && !u.list_mode)
            lv_obj_invalidate(u.canvas);
    }
    uint32_t aseq = acars_seq();
    if (aseq != u.last_acars_seq || vdl2_stats.avlc_ok != u.last_vdl2_ok) {
        u.last_acars_seq = aseq;
        u.last_vdl2_ok = vdl2_stats.avlc_ok;
        refresh_lists();
        if (u.canvas && !u.list_mode)
            lv_obj_invalidate(u.canvas);
    }
}

void acars_ui_closed(void)
{
    u.root = u.canvas = u.sidebar = u.list_box = 0;
    u.hdr_lbl = u.stat_lbl = u.view_lbl = u.mode_lbl = u.freq_lbl = u.son_btn = u.son_lbl = 0;
}
