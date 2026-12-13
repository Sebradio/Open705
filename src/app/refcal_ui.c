/* The REF ADJUST page (refcal_ui.h): what refcal.c does, and its keys. */
#include <stdint.h>

#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "refcal.h"
#include "refcal_ui.h"
#include "theme.h"

#define LIST_W  232                     /* the left half */
#define KEY_H   38
#define COL_X   244                     /* the right half */
#define VAL_DX  62                      /* a value after its label */
#define NAME_W  80                      /* a station's name in the list */
#define LEVEL_FULL 0x200                /* a full S-meter bar (0x100 about S9) */

static struct {
    lv_obj_t *root, *list;
    lv_obj_t *name[REFCAL_STATIONS], *track[REFCAL_STATIONS], *fill[REFCAL_STATIONS];
    lv_obj_t *station, *offset, *error, *trim, *saved, *snr, *msg, *bar, *bar_fill;
    lv_obj_t *k_start, *k_stop, *k_save, *stop_text;
    void (*exit)(void);
    unsigned seq;                       /* refcal.seq shown */
    int trim_shown, saved_trim, busy;   /* as shown */
    int bar_w, level_w;
} r;

static void on_key(lv_event_t *e)
{
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0:
        refcal_start();
        break;
    case 1:
        refcal_stop();
        break;
    case 2:
        if (refcal_busy()) {
            menu_ui_note("Running: saved when done");
        } else {
            refcal_save();
            menu_ui_note("Trim saved");
        }
        break;
    default:
        if (r.exit)
            r.exit();
        break;
    }
}

static lv_obj_t *key(int i, int y, const char *name)
{
    lv_obj_t *k = ui_box(r.root, 6 + i * 94, y, 88, KEY_H);

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_set_style_bg_color(k, ui_c(0x34445C), LV_STATE_PRESSED);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    if (*name)
        lv_obj_center(ui_text(k, &ui_font_bold_16, UI_FG, name));
    return k;
}

/* a dim label at (@x, @y) and the label for its value after it */
static lv_obj_t *field(int x, int y, const char *name, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = ui_text(r.root, &ui_font_semi_12, UI_DIM, name);

    lv_obj_set_pos(l, x, y + 3);
    l = ui_text(r.root, font, colour, "");
    lv_obj_set_pos(l, x + VAL_DX, y);
    return l;
}

/* a bar with round ends, @w wide, in @parent */
static lv_obj_t *pill(lv_obj_t *parent, int x, int y, int w, int h, uint32_t colour)
{
    lv_obj_t *p = ui_box(parent, x, y, w, h);

    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(p, ui_c(colour), 0);
    return p;
}

void refcal_ui_build(lv_obj_t *root, int top, void (*exit)(void))
{
    int h, ky, rh;

    lv_obj_update_layout(root);                 /* its size is known only after this */
    h = lv_obj_get_height(root);
    ky = h - KEY_H - 4;
    r.root = root;
    r.exit = exit;

    /* the stations, on a panel of their own: a row each */
    r.list = ui_box(root, 6, top + 4, LIST_W - 6, ky - top - 8);
    ui_panel_style(r.list, 6, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    rh = (ky - top - 16) / REFCAL_STATIONS;
    r.level_w = LIST_W - 6 - NAME_W - 22;
    for (int i = 0; i < REFCAL_STATIONS; i++) {
        int y = 4 + i * rh;

        r.name[i] = ui_text(r.list, &ui_font_semi_12, UI_FG, refcal_stations[i].name);
        lv_obj_set_pos(r.name[i], 8, y + (rh - 15) / 2);
        r.track[i] = pill(r.list, NAME_W + 8, y + (rh - 8) / 2, r.level_w, 8, UI_EDGE_DIM);
        r.fill[i] = pill(r.track[i], 0, 0, 8, 8, UI_DIM);
    }

    /* the figures */
    r.station = field(COL_X, top + 6, "Station", &ui_font_bold_16, UI_CYAN);
    r.offset = field(COL_X, top + 28, "Offset", &ui_font_bold_16, UI_FG);
    r.error = field(COL_X, top + 50, "Error", &ui_font_bold_16, UI_FG);
    r.trim = field(COL_X, top + 72, "Trim", &ui_font_bold_16, UI_AMBER);
    r.saved = field(COL_X, top + 94, "Saved", &ui_font_semi_14, UI_FG);
    r.snr = ui_text(root, &ui_font_semi_14, UI_DIM, "");
    lv_obj_set_pos(r.snr, COL_X + 120, top + 95);
    r.msg = ui_text(root, &ui_font_semi_14, UI_FG, "");
    lv_obj_set_pos(r.msg, COL_X, top + 120);
    r.bar_w = LV_HOR_RES - COL_X - 10;
    r.bar = pill(root, COL_X, ky - 20, r.bar_w, 10, UI_EDGE_DIM);
    r.bar_fill = pill(r.bar, 0, 0, 10, 10, UI_CYAN);

    r.k_start = key(0, ky, "START");
    r.k_stop = key(1, ky, "STOP");
    r.stop_text = lv_obj_get_child(r.k_stop, 0);
    r.k_save = key(2, ky, "SAVE");
    ui_return_icon(key(4, ky, ""));             /* back, as on the other pages */
    r.seq = refcal.seq - 1;                     /* everything at the first update */
    r.trim_shown = r.busy = -1;
    r.saved_trim = -2;                          /* -1 is "none" */
    refcal_ui_update();
}

void refcal_ui_closed(void)
{
    r.root = 0;
}

void refcal_ui_dial(int steps)
{
    refcal_move(steps);                         /* not while it runs */
}

/* @v thousandths as "+0.214" */
static void milli(char *t, int size, int v)
{
    unsigned m = (unsigned)(v < 0 ? -v : v);

    format(t, size, "%c%u.%03u", v < 0 ? '-' : '+', m / 1000, m % 1000);
}

void refcal_ui_update(void)
{
    char t[32], u[16];
    int busy = refcal_busy(), saved;

    if (!r.root)
        return;
    if (busy != r.busy) {
        r.busy = busy;
        ui_tile_style(r.k_start, busy ? UI_TILE_CYAN : UI_TILE_NORMAL);
        ui_tile_style(r.k_stop, busy ? UI_TILE_NORMAL : UI_TILE_OFF);
        lv_obj_set_style_text_color(r.stop_text, ui_c(busy ? UI_FG : UI_FAINT), 0);
    }
    if (radio_ref != r.trim_shown) {            /* by hand too */
        r.trim_shown = radio_ref;
        if (refcal.trim_old != radio_ref && refcal.state != REFCAL_IDLE)
            format(t, sizeof t, "%03X > %03X", refcal.trim_old, radio_ref);
        else
            format(t, sizeof t, "%03X", radio_ref);
        lv_label_set_text(r.trim, t);
    }
    saved = refcal_saved();
    if (saved != r.saved_trim) {
        r.saved_trim = saved;
        if (saved < 0)
            lv_label_set_text(r.saved, "none (0FF)");
        else {
            format(t, sizeof t, "%03X", saved);
            lv_label_set_text(r.saved, t);
        }
    }
    if (refcal.seq == r.seq)
        return;
    r.seq = refcal.seq;
    r.trim_shown = -1;                          /* "old > new" may have changed */

    for (int i = 0; i < REFCAL_STATIONS; i++) {
        int lv = refcal.level[i], w;

        w = lv < 0 ? 0 : (lv > LEVEL_FULL ? LEVEL_FULL : lv) * r.level_w / LEVEL_FULL;
        if (w < 8)
            w = 8;
        lv_obj_set_width(r.fill[i], w);
        lv_obj_set_style_bg_color(r.fill[i], ui_c(lv < 0 ? UI_EDGE_DIM
                                                  : i == refcal.station ? UI_CYAN : UI_DIM), 0);
        lv_obj_set_style_text_color(r.name[i], ui_c(i == refcal.scan_at ? UI_AMBER
                                                     : i == refcal.station && refcal.scan_at < 0 ? UI_CYAN
                                                     : UI_FG), 0);
    }
    lv_label_set_text(r.station, refcal.station >= 0 && refcal.scan_at < 0
                      ? refcal_stations[refcal.station].name : "-");
    if (refcal.have) {
        int e = refcal.err_ppb, good = e < REFCAL_GOOD_PPB && e > -REFCAL_GOOD_PPB;

        milli(u, sizeof u, refcal.off_mhz);
        format(t, sizeof t, "%s Hz", u);
        lv_label_set_text(r.offset, t);
        milli(u, sizeof u, e);
        format(t, sizeof t, "%s ppm", u);
        lv_label_set_text(r.error, t);
        lv_obj_set_style_text_color(r.error, ui_c(good ? UI_GREEN : UI_AMBER), 0);
    } else {
        lv_label_set_text(r.offset, "-");
        lv_label_set_text(r.error, "-");
        lv_obj_set_style_text_color(r.error, ui_c(UI_FG), 0);
    }
    if (refcal.station >= 0 && refcal.state != REFCAL_SCAN) {
        format(t, sizeof t, "SNR %d dB", refcal.snr_db);
        lv_label_set_text(r.snr, t);
    } else {
        lv_label_set_text(r.snr, "");
    }
    lv_label_set_text(r.msg, refcal.state == REFCAL_IDLE ? "START: the strongest station" : refcal.msg);
    lv_obj_set_style_text_color(r.msg, ui_c(refcal.state == REFCAL_FAILED ? UI_RED
                                            : refcal.state == REFCAL_DONE ? UI_GREEN : UI_FG), 0);
    lv_obj_set_width(r.bar_fill, 10 + (r.bar_w - 10) * refcal.progress / 100);
}
