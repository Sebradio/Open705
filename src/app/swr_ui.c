/* Graphical SWR Curve Analyzer (swr_ui.h). Runs inside the GUI task. */
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "theme.h"
#include "swr_ui.h"

#define SWR_MAX_PTS 17
#define SWR_TX_PCT  10                  /* safe low sweep power: 10% (~0.5-1 W) */
#define SWR_SETTLE_MS 120               /* time after frequency change before TX */
#define SWR_MEAS_MS   140               /* brief carrier duration to read FORL/REFL */
#define SWR_COOL_MS    80               /* pause after TX off before next point */

#define G_X 38
#define G_Y 4
#define G_W 428
#define G_H 126

enum { K_SWEEP, K_STEP, K_PTS, K_RETURN };
enum { ST_IDLE, ST_TUNE, ST_TX_WAIT, ST_TX_MEAS, ST_COOL };

static const uint32_t step_list[] = { 10000u, 50000u, 100000u, 250000u, 500000u, 1000000u };
static const char *const step_names[] = { "10k", "50k", "100k", "250k", "500k", "1M" };
static const int pts_list[] = { 5, 9, 13, 17 };

static struct {
    lv_obj_t *root, *graph, *info, *btn_sweep, *lbl_sweep, *lbl_step, *lbl_pts;
    void (*exit_cb)(void);
    int top, h;
    int step_i, pts_i;
    uint32_t center_hz;
    uint32_t pt_hz[SWR_MAX_PTS];
    int pt_swr[SWR_MAX_PTS];            /* SWR x 10 (-1 = not measured / skipped) */
    int n_pts, idx, st;
    TickType_t t0;
    /* saved radio state restored when sweep stops or page closes */
    int saved;
    uint32_t save_hz, save_off, save_split;
    int save_mode, save_dup, save_pwr;
} s;

static void restore_radio(void)
{
    if (!s.saved)
        return;
    radio_want_tx = 0;
    radio_tx_power = s.save_pwr;
    radio_set_dup(s.save_dup, s.save_off, s.save_split);
    if (s.save_hz && radio_can_tune(s.save_hz))
        radio_request(s.save_hz, s.save_mode);
    s.saved = 0;
}

static void stop_sweep(void)
{
    s.st = ST_IDLE;
    restore_radio();
    if (s.lbl_sweep) {
        lv_label_set_text(s.lbl_sweep, "SWEEP");
        ui_tile_style(s.btn_sweep, UI_TILE_CYAN);
    }
}

static void update_info(void)
{
    char t[72];
    int best_i = -1, best_swr = 9999;

    if (!s.info)
        return;
    for (int i = 0; i < s.n_pts; i++)
        if (s.pt_swr[i] > 0 && s.pt_swr[i] < best_swr) {
            best_swr = s.pt_swr[i];
            best_i = i;
        }
    if (s.st != ST_IDLE) {
        uint32_t f = s.pt_hz[s.idx];
        lv_snprintf(t, sizeof t, "Balayage %d/%d  %lu.%03lu MHz (10%%)",
                    s.idx + 1, s.n_pts,
                    (unsigned long)(f / 1000000u), (unsigned long)(f / 1000u % 1000u));
    } else if (best_i >= 0) {
        uint32_t f = s.pt_hz[best_i];
        lv_snprintf(t, sizeof t, "Min SWR %d.%d @ %lu.%03lu MHz  (Ctr %lu.%03lu)",
                    best_swr / 10, best_swr % 10,
                    (unsigned long)(f / 1000000u), (unsigned long)(f / 1000u % 1000u),
                    (unsigned long)(s.center_hz / 1000000u), (unsigned long)(s.center_hz / 1000u % 1000u));
    } else {
        lv_snprintf(t, sizeof t, "Centre %lu.%03lu MHz  Pas %s  %d pts  Pwr 10%%",
                    (unsigned long)(s.center_hz / 1000000u), (unsigned long)(s.center_hz / 1000u % 1000u),
                    step_names[s.step_i], s.n_pts);
    }
    lv_label_set_text(s.info, t);
}

static void setup_points(void)
{
    uint32_t step = step_list[s.step_i];
    int n = pts_list[s.pts_i], half = n / 2;

    s.n_pts = n;
    for (int i = 0; i < n; i++) {
        int64_t f = (int64_t)s.center_hz + (int64_t)(i - half) * (int64_t)step;
        s.pt_hz[i] = f > 30000 ? (uint32_t)f : 30000u;
        s.pt_swr[i] = -1;
    }
    if (s.graph)
        lv_obj_invalidate(s.graph);
    update_info();
}

static void start_sweep(void)
{
    if (!radio.rx) {
        menu_ui_note_in("DSP non pret", UI_RED);
        return;
    }
    s.center_hz = radio.hz ? radio.hz : 145000000u;
    setup_points();
    s.save_hz = radio.hz;
    s.save_mode = radio.mode;
    s.save_dup = radio.dup;
    s.save_off = radio.dup_offset_hz;
    s.save_split = radio.split_tx_hz;
    s.save_pwr = radio_tx_power;
    s.saved = 1;
    radio_set_dup(RADIO_DUP_OFF, 0, 0);
    radio_tx_power = SWR_TX_PCT;
    s.idx = 0;
    s.st = ST_TUNE;
    s.t0 = xTaskGetTickCount();
    if (s.lbl_sweep) {
        lv_label_set_text(s.lbl_sweep, "STOP");
        ui_tile_style(s.btn_sweep, UI_TILE_NORMAL);
    }
    update_info();
}

static void on_graph_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_draw_line_dsc_t ld;
    lv_draw_rect_dsc_t rd;
    lv_draw_label_dsc_t td;

    lv_obj_get_coords(lv_event_get_target(e), &a);
    int gx = a.x1 + G_X, gy = a.y1 + G_Y, gw = G_W, gh = G_H;

    /* Background + border */
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = ui_c(0x0A0E14);
    rd.bg_opa = LV_OPA_COVER;
    rd.border_color = ui_c(UI_EDGE);
    rd.border_width = 1;
    lv_area_t box = { gx, gy, gx + gw - 1, gy + gh - 1 };
    lv_draw_rect(layer, &rd, &box);

    /* Horizontal SWR grid lines: 1.5, 2.0, 2.5, 3.0 (scale 1.0 bottom .. 3.5 top) */
    static const int gvals[4] = { 15, 20, 25, 30 };
    static const char *const glbls[4] = { "1.5", "2.0", "2.5", "3.0" };
    lv_draw_line_dsc_init(&ld);
    ld.width = 1;
    lv_draw_label_dsc_init(&td);
    td.font = &ui_font_semi_12;
    td.align = LV_TEXT_ALIGN_RIGHT;
    for (int k = 0; k < 4; k++) {
        int y = gy + gh - 1 - (gvals[k] - 10) * (gh - 2) / 25;
        ld.color = ui_c(gvals[k] == 20 ? 0x506078 : 0x263040);
        ld.p1.x = gx + 1; ld.p1.y = y;
        ld.p2.x = gx + gw - 2; ld.p2.y = y;
        lv_draw_line(layer, &ld);
        td.color = ui_c(gvals[k] == 30 ? UI_RED : gvals[k] == 20 ? UI_AMBER : UI_DIM);
        td.text = glbls[k];
        lv_area_t la = { a.x1 + 2, y - 6, gx - 4, y + 8 };
        lv_draw_label(layer, &td, &la);
    }

    /* Find minimum SWR bar to highlight */
    int best_i = -1, best_swr = 9999;
    for (int i = 0; i < s.n_pts; i++)
        if (s.pt_swr[i] > 0 && s.pt_swr[i] < best_swr) {
            best_swr = s.pt_swr[i];
            best_i = i;
        }

    /* Bars + connected curve */
    int n = s.n_pts > 0 ? s.n_pts : 1;
    int col_w = gw / n;
    int bw = col_w > 10 ? col_w - 6 : col_w - 2;
    if (bw < 4) bw = 4;
    int px_prev = -1, py_prev = -1;

    for (int i = 0; i < n; i++) {
        int cx = gx + i * gw / n + gw / (2 * n);
        int swr = s.pt_swr[i];
        if (swr <= 0)
            continue;
        int clamped = swr < 10 ? 10 : swr > 35 ? 35 : swr;
        int top_y = gy + gh - 1 - (clamped - 10) * (gh - 6) / 25;
        if (top_y > gy + gh - 4) top_y = gy + gh - 4;
        uint32_t col = swr <= 15 ? UI_GREEN : swr <= 20 ? UI_CYAN : swr <= 30 ? UI_AMBER : UI_RED;

        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = ui_c(col);
        rd.bg_opa = (i == best_i) ? LV_OPA_COVER : LV_OPA_70;
        rd.radius = 2;
        lv_area_t ba = { cx - bw / 2, top_y, cx + bw / 2, gy + gh - 2 };
        lv_draw_rect(layer, &rd, &ba);

        if (px_prev >= 0) {
            ld.color = ui_c(0xFFFFFF);
            ld.width = 2;
            ld.p1.x = px_prev; ld.p1.y = py_prev;
            ld.p2.x = cx;      ld.p2.y = top_y;
            lv_draw_line(layer, &ld);
        }
        px_prev = cx;
        py_prev = top_y;
    }

    /* Edge & center frequency labels under the graph */
    if (n >= 3) {
        char f0[16], fm[16], f1[16];
        lv_snprintf(f0, sizeof f0, "%lu.%03lu", (unsigned long)(s.pt_hz[0] / 1000000u),
                    (unsigned long)(s.pt_hz[0] / 1000u % 1000u));
        lv_snprintf(fm, sizeof fm, "%lu.%03lu", (unsigned long)(s.pt_hz[n / 2] / 1000000u),
                    (unsigned long)(s.pt_hz[n / 2] / 1000u % 1000u));
        lv_snprintf(f1, sizeof f1, "%lu.%03lu", (unsigned long)(s.pt_hz[n - 1] / 1000000u),
                    (unsigned long)(s.pt_hz[n - 1] / 1000u % 1000u));
        td.color = ui_c(UI_DIM);
        td.align = LV_TEXT_ALIGN_LEFT;
        td.text = f0;
        lv_area_t l0 = { gx, gy + gh + 2, gx + 120, gy + gh + 16 };
        lv_draw_label(layer, &td, &l0);
        td.color = ui_c(UI_FG);
        td.align = LV_TEXT_ALIGN_CENTER;
        td.text = fm;
        lv_area_t lm = { gx + gw / 2 - 60, gy + gh + 2, gx + gw / 2 + 60, gy + gh + 16 };
        lv_draw_label(layer, &td, &lm);
        td.color = ui_c(UI_DIM);
        td.align = LV_TEXT_ALIGN_RIGHT;
        td.text = f1;
        lv_area_t l1 = { gx + gw - 120, gy + gh + 2, gx + gw, gy + gh + 16 };
        lv_draw_label(layer, &td, &l1);
    }
}

static void on_key(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);

    if (id == K_SWEEP) {
        if (s.st != ST_IDLE)
            stop_sweep();
        else
            start_sweep();
    } else if (id == K_STEP && s.st == ST_IDLE) {
        s.step_i = (s.step_i + 1) % (int)(sizeof step_list / sizeof step_list[0]);
        lv_label_set_text_fmt(s.lbl_step, "PAS %s", step_names[s.step_i]);
        setup_points();
    } else if (id == K_PTS && s.st == ST_IDLE) {
        s.pts_i = (s.pts_i + 1) % (int)(sizeof pts_list / sizeof pts_list[0]);
        lv_label_set_text_fmt(s.lbl_pts, "%d PTS", pts_list[s.pts_i]);
        setup_points();
    } else if (id == K_RETURN) {
        stop_sweep();
        if (s.exit_cb)
            s.exit_cb();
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

void swr_ui_build(lv_obj_t *root, int top, void (*exit_cb)(void))
{
    int ky;
    char buf[16];

    lv_obj_update_layout(root);
    s.root = root;
    s.top = top;
    s.h = lv_obj_get_height(root);
    s.exit_cb = exit_cb;
    s.st = ST_IDLE;
    s.saved = 0;
    s.center_hz = radio.hz ? radio.hz : 145000000u;
    if (!s.step_i && s.center_hz >= 140000000u)
        s.step_i = 2;                   /* default 100 kHz on V/UHF, 50 kHz on HF */
    if (!s.pts_i)
        s.pts_i = 1;                    /* default 9 points */

    s.info = ui_text(root, &ui_font_semi_14, UI_CYAN, "");
    lv_obj_set_pos(s.info, 12, top + 4);

    s.graph = ui_box(root, 0, top + 22, LV_HOR_RES, G_H + 22);
    lv_obj_add_event_cb(s.graph, on_graph_draw, LV_EVENT_DRAW_MAIN_END, 0);

    ky = s.h - 38;
    s.btn_sweep = make_btn(root, 10, ky, 110, 34, K_SWEEP, "SWEEP", UI_TILE_CYAN, &s.lbl_sweep);
    lv_snprintf(buf, sizeof buf, "PAS %s", step_names[s.step_i]);
    make_btn(root, 128, ky, 114, 34, K_STEP, buf, UI_TILE_NORMAL, &s.lbl_step);
    lv_snprintf(buf, sizeof buf, "%d PTS", pts_list[s.pts_i]);
    make_btn(root, 250, ky, 104, 34, K_PTS, buf, UI_TILE_NORMAL, &s.lbl_pts);
    ui_return_icon(make_btn(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky,
                            UI_POPUP_RETURN_W, 34, K_RETURN, "", UI_TILE_NORMAL, 0));
    setup_points();
}

void swr_ui_update(void)
{
    TickType_t now = xTaskGetTickCount();

    if (s.st == ST_IDLE || !s.root)
        return;
    if (s.st == ST_TUNE) {
        if (s.idx >= s.n_pts) {
            stop_sweep();
            update_info();
            return;
        }
        uint32_t f = s.pt_hz[s.idx];
        if (!radio_can_tune(f) || (f >= 200000000u && f < 400000000u)) {
            s.pt_swr[s.idx] = -1;
            s.idx++;
            return;
        }
        /* Use CW carrier (or FM carrier if CW not allowed) for steady unmodulated SWR reading */
        int m = radio_mode_ok(RADIO_FM, f) ? RADIO_FM : RADIO_CW;
        radio_request(f, m);
        s.t0 = now;
        s.st = ST_TX_WAIT;
        update_info();
    } else if (s.st == ST_TX_WAIT) {
        if (now - s.t0 >= pdMS_TO_TICKS(SWR_SETTLE_MS)) {
            if (!radio_tx_possible()) {
                s.pt_swr[s.idx] = -1;
                s.idx++;
                s.st = ST_TUNE;
                return;
            }
            radio_want_tx = 1;          /* 1 s safety cap; we stop it at SWR_MEAS_MS */
            s.t0 = now;
            s.st = ST_TX_MEAS;
        }
    } else if (s.st == ST_TX_MEAS) {
        if (now - s.t0 >= pdMS_TO_TICKS(SWR_MEAS_MS)) {
            int swr = radio_tx_swr;
            if (swr < 0 && radio_tx.on) {
                int band = radio_tx.tx_band >= 0 ? radio_tx.tx_band : radio.band;
                int g = radio_tx_gamma(band, radio_tx.now[0], radio_tx.now[1]);
                swr = radio_tx_swr_x10(g);
            }
            s.pt_swr[s.idx] = swr > 0 ? swr : 10;
            radio_want_tx = 0;
            s.t0 = now;
            s.st = ST_COOL;
            lv_obj_invalidate(s.graph);
            update_info();
        }
    } else if (s.st == ST_COOL) {
        if (!radio_tx.on && now - s.t0 >= pdMS_TO_TICKS(SWR_COOL_MS)) {
            s.idx++;
            s.st = ST_TUNE;
        }
    }
}

void swr_ui_closed(void)
{
    stop_sweep();
    s.root = s.graph = s.info = s.btn_sweep = s.lbl_sweep = s.lbl_step = s.lbl_pts = 0;
}
