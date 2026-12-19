/* The METER multi-bargraph page (meter_ui.h). */
#include <stdint.h>
#include "charger.h"
#include "lib.h"
#include "meter_ui.h"
#include "popup.h"
#include "radio.h"
#include "theme.h"

#define BAR_X  64
#define BAR_W  294
#define BAR_H  16
#define ROW_H  30
#define KEY_H  34

enum { M_S, M_PO, M_SWR, M_ALC, M_ID, M_VD, M_COUNT };

static struct {
    lv_obj_t *root;
    lv_obj_t *fill[M_COUNT];
    lv_obj_t *val[M_COUNT];
    lv_obj_t *info;
    void (*exit)(void);
} mt;

static void on_ret(lv_event_t *e)
{
    (void)e;
    if (mt.exit)
        mt.exit();
}

static void set_bar(int idx, int pct, uint32_t col, const char *txt)
{
    int w;

    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    w = (BAR_W - 2) * pct / 100;
    lv_obj_set_width(mt.fill[idx], w > 0 ? w : 1);
    lv_obj_set_style_bg_opa(mt.fill[idx], w > 0 ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(mt.fill[idx], ui_c(col), 0);
    lv_label_set_text(mt.val[idx], txt);
}

void meter_ui_build(lv_obj_t *root, int top, void (*exit)(void))
{
    static const char *const names[M_COUNT] = { "S", "Po", "SWR", "ALC", "ID", "VD" };
    int h, ky;

    lv_obj_update_layout(root);
    h = lv_obj_get_height(root);
    mt.root = root;
    mt.exit = exit;

    for (int i = 0; i < M_COUNT; i++) {
        int y = top + 10 + i * ROW_H;
        lv_obj_t *lbl = ui_text(root, &ui_font_bold_16, UI_CYAN, names[i]);
        lv_obj_t *bg = ui_box(root, BAR_X, y + 2, BAR_W, BAR_H);

        lv_obj_set_pos(lbl, 12, y + 1);
        lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bg, ui_c(UI_PANEL), 0);
        lv_obj_set_style_border_width(bg, 1, 0);
        lv_obj_set_style_border_color(bg, ui_c(UI_EDGE), 0);
        lv_obj_set_style_radius(bg, 3, 0);

        mt.fill[i] = ui_box(bg, 1, 1, 1, BAR_H - 2);
        lv_obj_set_style_radius(mt.fill[i], 2, 0);

        mt.val[i] = ui_text(root, &ui_font_bold_16, UI_FG, "--");
        lv_obj_set_pos(mt.val[i], BAR_X + BAR_W + 10, y + 1);
    }

    ky = h - KEY_H - 4;
    mt.info = ui_text(root, &ui_font_semi_14, UI_DIM, "");
    lv_obj_set_pos(mt.info, 12, ky + 8);

    lv_obj_t *ret = ui_box(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky, UI_POPUP_RETURN_W, KEY_H);
    ui_tile_style(ret, UI_TILE_NORMAL);
    lv_obj_add_flag(ret, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ret, on_ret, LV_EVENT_CLICKED, 0);
    ui_return_icon(ret);

    meter_ui_update();
}

void meter_ui_closed(void)
{
    mt.root = 0;
}

void meter_ui_update(void)
{
    char t[48];
    int db, pct;

    if (!mt.root)
        return;

    /* S-meter (-54 .. +60 dB over S9) */
    if (radio.rx && radio.smeter >= 0) {
        db = radio_smeter_db(radio.smeter);
        pct = (db + 54) * 100 / 114;
        if (db > 0)
            lv_snprintf(t, sizeof t, "S9+%ddB", db);
        else
            lv_snprintf(t, sizeof t, "S%d", db <= -48 ? 1 : 9 + (db - 3) / 6);
        set_bar(M_S, pct, db > 0 ? UI_RED : UI_CYAN, t);
    } else {
        set_bar(M_S, 0, UI_DIM, "--");
    }

    /* TX meters (live when TX, 0 when RX) */
    if (radio_tx.on) {
        int po = radio_tx_po_mw(radio.band, radio_tx.now[0]);
        int g = radio_tx_gamma(radio.band, radio_tx.now[0], radio_tx.now[1]);
        int swr = radio_tx_swr_x10(g);
        int alc = radio_tx_alc_pct(radio.band, radio_tx.alcl);
        int id = radio_tx_id_ma(radio_tx.now[2]);

        if (po >= 0) {
            lv_snprintf(t, sizeof t, "%d.%02d W", po / 1000, po % 1000 / 10);
            set_bar(M_PO, po / 100, UI_GREEN, t);
        } else {
            set_bar(M_PO, 0, UI_DIM, "--");
        }
        if (swr >= 999) {
            set_bar(M_SWR, 100, UI_RED, ">9.9");
        } else if (swr >= 10) {
            lv_snprintf(t, sizeof t, "%d.%d", swr / 10, swr % 10);
            set_bar(M_SWR, (swr - 10) * 100 / 30, swr >= 25 ? UI_RED : swr >= 18 ? UI_AMBER : UI_GREEN, t);
        } else {
            set_bar(M_SWR, 0, UI_DIM, "--");
        }
        if (alc >= 0) {
            lv_snprintf(t, sizeof t, "%d%%", alc);
            set_bar(M_ALC, alc, alc > 85 ? UI_AMBER : UI_CYAN, t);
        } else {
            set_bar(M_ALC, 0, UI_DIM, "--");
        }
        lv_snprintf(t, sizeof t, "%d.%02d A", id / 1000, id % 1000 / 10);
        set_bar(M_ID, id * 100 / 3500, id > 2800 ? UI_RED : UI_CYAN, t);
    } else {
        set_bar(M_PO, 0, UI_DIM, "RX");
        set_bar(M_SWR, 0, UI_DIM, "--");
        set_bar(M_ALC, 0, UI_DIM, "--");
        set_bar(M_ID, 0, UI_DIM, "--");
    }

    /* VD / Battery */
    int mv = radio_vd_mv > 0 ? radio_vd_mv : (charger.ok ? charger.vbat_mv : 0);
    if (mv > 0) {
        lv_snprintf(t, sizeof t, "%d.%02d V", mv / 1000, mv % 1000 / 10);
        set_bar(M_VD, (mv - 6000) * 100 / 8500, mv < 6800 ? UI_RED : UI_GREEN, t);
    } else {
        set_bar(M_VD, 0, UI_DIM, "--");
    }

    int bpct = charger_percent();
    lv_snprintf(t, sizeof t, "RF %d%%  SQL %d%%  Batt %d%%  %s",
                radio_tx_power, radio.sql * 100 / 255, bpct >= 0 ? bpct : 0,
                radio.ovf ? "OVF!" : radio_tx.on ? "TX" : "RX");
    lv_label_set_text(mt.info, t);
}
