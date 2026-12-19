/* The SCAN control page (scan_ui.h). */
#include <stdint.h>
#include "lib.h"
#include "mem.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "scan.h"
#include "scan_ui.h"
#include "theme.h"

#define KEY_H 34

enum {
    K_MEM_SCAN = 1, K_ZONE, K_VFO_SCAN, K_BAND, K_RESUME, K_SQ_DN, K_SQ_UP, K_SKIP, K_STOP, K_RETURN,
};

struct vfo_preset {
    const char *name;
    uint32_t lo, hi, step;
    int mode;
};

static const struct vfo_preset presets[] = {
    { "2m FM 144-146",    144000000u, 146000000u, 12500u, RADIO_FM },
    { "70cm FM 430-440",  430000000u, 440000000u, 12500u, RADIO_FM },
    { "PMR446 446.0-446.2", 446006250u, 446193750u, 12500u, RADIO_FM },
    { "Air AM 118-137",   118000000u, 137000000u, 25000u, RADIO_AM },
    { "TETRA 410-430",    410000000u, 430000000u, 25000u, RADIO_TETRA },
    { "WFM 88-108",        88000000u, 108000000u, 100000u, RADIO_WFM },
};
#define N_PRESETS ((int)(sizeof presets / sizeof presets[0]))

static struct {
    lv_obj_t *root;
    int zone;                           /* -1 = All */
    int preset;
    lv_obj_t *status, *freq;
    lv_obj_t *mem_btn, *mem_lbl, *zone_lbl;
    lv_obj_t *vfo_btn, *vfo_lbl, *band_lbl;
    lv_obj_t *res_lbl, *sq_lbl;
    void (*exit)(void);
} sc;

static void refresh(void)
{
    char t[64], zn[MEM_NAME_LEN];

    if (!sc.root)
        return;

    if (sc.zone >= mem_zone_count())
        sc.zone = -1;

    if (scan.kind == SCAN_MEM) {
        struct mem_chan c;
        const char *cn = mem_get(scan.chan_idx, &c) ? c.name : "";

        lv_snprintf(t, sizeof t, "MEM #%d %s%s  (%lu)", scan.chan_idx + 1, cn,
                    scan.paused ? " [SIGNAL]" : "", (unsigned long)scan.hits);
        lv_obj_set_style_text_color(sc.status, ui_c(scan.paused ? UI_GREEN : UI_CYAN), 0);
    } else if (scan.kind == SCAN_VFO) {
        lv_snprintf(t, sizeof t, "VFO %s  %s  (%lu)", mem_mode_name(scan.vfo_mode),
                    scan.paused ? "[SIGNAL]" : "Balayage...", (unsigned long)scan.hits);
        lv_obj_set_style_text_color(sc.status, ui_c(scan.paused ? UI_GREEN : UI_CYAN), 0);
    } else {
        lv_snprintf(t, sizeof t, "Scan inactif  (%d memoires)", mem_count());
        lv_obj_set_style_text_color(sc.status, ui_c(UI_DIM), 0);
    }
    lv_label_set_text(sc.status, t);

    uint32_t hz = radio.hz;
    int db = radio.rx && radio.smeter >= 0 ? radio_smeter_db(radio.smeter) : -54;
    lv_snprintf(t, sizeof t, "%lu.%03lu.%02lu MHz  %s  S%d",
                (unsigned long)(hz / 1000000u), (unsigned long)(hz / 1000u % 1000u),
                (unsigned long)(hz % 1000u / 10u), mem_mode_name(radio.mode),
                db > 0 ? 9 : (db <= -48 ? 1 : 9 + (db - 3) / 6));
    lv_label_set_text(sc.freq, t);

    ui_tile_style(sc.mem_btn, scan.kind == SCAN_MEM ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_label_set_text(sc.mem_lbl, scan.kind == SCAN_MEM ? "STOP MEM" : "SCAN MEM");

    if (sc.zone < 0)
        lv_label_set_text(sc.zone_lbl, "Zone: Toutes");
    else {
        mem_zone_get(sc.zone, zn, sizeof zn);
        lv_snprintf(t, sizeof t, "Z%d: %s", sc.zone + 1, zn);
        lv_label_set_text(sc.zone_lbl, t);
    }

    ui_tile_style(sc.vfo_btn, scan.kind == SCAN_VFO ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_label_set_text(sc.vfo_lbl, scan.kind == SCAN_VFO ? "STOP VFO" : "SCAN VFO");
    lv_label_set_text(sc.band_lbl, presets[sc.preset].name);

    lv_snprintf(t, sizeof t, "Reprise: %s", scan_resume_name(scan.resume));
    lv_label_set_text(sc.res_lbl, t);

    int s_u = scan.sq_db > 0 ? 9 : (scan.sq_db <= -48 ? 1 : 9 + (scan.sq_db - 3) / 6);
    lv_snprintf(t, sizeof t, "Seuil: S%d (%+ddB)", s_u, scan.sq_db);
    lv_label_set_text(sc.sq_lbl, t);
}

static void on_key(lv_event_t *e)
{
    const struct vfo_preset *p = &presets[sc.preset];

    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_MEM_SCAN:
        if (scan.kind == SCAN_MEM) {
            scan_stop();
        } else if (scan_start_mem(sc.zone, 0) < 0) {
            menu_ui_note_in("Aucun canal a scanner", UI_AMBER);
        }
        break;
    case K_ZONE:
        sc.zone++;
        if (sc.zone >= mem_zone_count())
            sc.zone = -1;
        break;
    case K_VFO_SCAN:
        if (scan.kind == SCAN_VFO) {
            scan_stop();
        } else if (scan_start_vfo(p->lo, p->hi, p->step, p->mode) < 0) {
            menu_ui_note_in("Plage VFO invalide", UI_AMBER);
        }
        break;
    case K_BAND:
        sc.preset = (sc.preset + 1) % N_PRESETS;
        break;
    case K_RESUME:
        scan_set_resume((enum scan_resume)((scan.resume + 1) % SCAN_RES_N));
        break;
    case K_SQ_DN:
        scan_set_sq_db(scan.sq_db - 6);
        break;
    case K_SQ_UP:
        scan_set_sq_db(scan.sq_db + 6);
        break;
    case K_SKIP:
        scan_skip_current();
        break;
    case K_STOP:
        scan_stop();
        break;
    default:
        if (sc.exit)
            sc.exit();
        return;
    }
    refresh();
}

static lv_obj_t *btn(lv_obj_t *parent, int x, int y, int w, int h, int id, const char *txt,
                     lv_obj_t **out_lbl)
{
    lv_obj_t *k = ui_box(parent, x, y, w, h);

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    if (txt && *txt) {
        lv_obj_t *l = ui_text(k, &ui_font_bold_16, UI_FG, txt);
        lv_obj_center(l);
        if (out_lbl)
            *out_lbl = l;
    }
    return k;
}

void scan_ui_build(lv_obj_t *root, int top, void (*exit)(void))
{
    int h, ky;

    lv_obj_update_layout(root);
    h = lv_obj_get_height(root);
    sc.root = root;
    sc.exit = exit;
    sc.zone = -1;

    /* Status box */
    lv_obj_t *box = ui_box(root, 8, top + 6, LV_HOR_RES - 16, 46);
    ui_panel_style(box, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    sc.status = ui_text(box, &ui_font_bold_16, UI_CYAN, "");
    lv_obj_set_pos(sc.status, 10, 4);
    sc.freq = ui_text(box, &ui_font_semi_14, UI_FG, "");
    lv_obj_set_pos(sc.freq, 10, 24);

    /* Row 1: Memory Scan + Zone */
    sc.mem_btn = btn(root, 8, top + 60, 150, 38, K_MEM_SCAN, "SCAN MEM", &sc.mem_lbl);
    btn(root, 166, top + 60, 306, 38, K_ZONE, "Zone: Toutes", &sc.zone_lbl);

    /* Row 2: VFO Scan + Preset band */
    sc.vfo_btn = btn(root, 8, top + 106, 150, 38, K_VFO_SCAN, "SCAN VFO", &sc.vfo_lbl);
    btn(root, 166, top + 106, 306, 38, K_BAND, presets[0].name, &sc.band_lbl);

    /* Row 3: Resume + S threshold */
    btn(root, 8, top + 152, 166, 34, K_RESUME, "Reprise: 2s", &sc.res_lbl);
    btn(root, 182, top + 152, 44, 34, K_SQ_DN, "-", 0);
    sc.sq_lbl = ui_text(root, &ui_font_bold_16, UI_FG, "");
    lv_obj_set_pos(sc.sq_lbl, 232, top + 160);
    btn(root, 428, top + 152, 44, 34, K_SQ_UP, "+", 0);

    /* Bottom bar: SKIP, STOP, RETURN */
    ky = h - KEY_H - 4;
    btn(root, 8, ky, 140, KEY_H, K_SKIP, "SUIVANT", 0);
    btn(root, 156, ky, 140, KEY_H, K_STOP, "ARRET", 0);
    ui_return_icon(btn(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky, UI_POPUP_RETURN_W, KEY_H,
                       K_RETURN, "", 0));

    refresh();
}

void scan_ui_closed(void)
{
    sc.root = 0;
}

void scan_ui_update(void)
{
    if (sc.root)
        refresh();
}
