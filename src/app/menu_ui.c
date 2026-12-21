/* The MENU and QUICK MENU pages: see menu_ui.h.
 *
 * Laid out as the stock screens (the MENU grid of 2 x 5 tiles with the
 * page numbers and a return key under it; the lists with four rows and the
 * up / down / return column at the right), drawn in this firmware's own
 * look (theme.h). The tiles' pictures are ours: a few lines each. */
#include "FreeRTOS.h"
#include "task.h"
#include "bt.h"
#include "call_log.h"
#include "call_ui.h"
#include "dials.h"
#include "gps_ui.h"
#include "mem.h"
#include "mem_ui.h"
#include "meter_ui.h"
#include "swr_ui.h"
#include "aprs_ui.h"
#include "acars_ui.h"
#include "meshcore_ui.h"
#include "radio.h"
#include "refcal_ui.h"
#include "remote.h"
#include "scan.h"
#include "scan_ui.h"
#include "dvgw_ui.h"
#include "wifi_ui.h"
#include "battery_ui.h"
#include "keys.h"
#include "radio_ui.h"
#include "menu_ui.h"
#include "entry.h"
#include "popup.h"
#include "settings.h"
#include "theme.h"
#include "../modes/tetra.h"

#define TOP      23                     /* under the status bar */
#define BAR_H    22                     /* the title bar */
#define NOTE_MS  1500

/* ------------------------------------------------------------ the tiles' pictures */

enum icon {
    I_SCOPE, I_AUDIO, I_VOICE, I_METER, I_SWR, I_MEMORY, I_SCAN, I_MPAD, I_RECORD, I_SET,
    I_DVMEM, I_CS, I_CD, I_REPLY, I_GW, I_AVIA, I_GPS, I_DTMF, I_MESH, I_KEYER,
};

static lv_layer_t *ilayer;
static int ix, iy;                      /* the picture's top left (it is 40 x 30) */
static lv_color_t icol;

static void ln(int x1, int y1, int x2, int y2, int w)
{
    lv_draw_line_dsc_t d;

    lv_draw_line_dsc_init(&d);
    d.color = icol;
    d.width = w;
    d.round_start = d.round_end = 1;
    d.p1.x = ix + x1;
    d.p1.y = iy + y1;
    d.p2.x = ix + x2;
    d.p2.y = iy + y2;
    lv_draw_line(ilayer, &d);
}

/* a rectangle's outline (@fill: filled), corners @r */
static void rect(int x, int y, int w, int h, int r, int fill)
{
    lv_draw_rect_dsc_t d;
    lv_area_t a = { ix + x, iy + y, ix + x + w - 1, iy + y + h - 1 };

    lv_draw_rect_dsc_init(&d);
    d.radius = r;
    d.bg_opa = fill ? LV_OPA_COVER : LV_OPA_TRANSP;
    d.bg_color = icol;
    d.border_width = fill ? 0 : 2;
    d.border_color = icol;
    lv_draw_rect(ilayer, &d, &a);
}

static void arc(int cx, int cy, int r, int a0, int a1, int w)
{
    lv_draw_arc_dsc_t d;

    lv_draw_arc_dsc_init(&d);
    d.color = icol;
    d.width = w;
    d.center.x = ix + cx;
    d.center.y = iy + cy;
    d.radius = r;
    d.start_angle = a0;                 /* degrees, clockwise from 3 o'clock */
    d.end_angle = a1;
    d.rounded = 1;
    lv_draw_arc(ilayer, &d);
}

static void text(int x, int y, const char *t)
{
    lv_draw_label_dsc_t d;
    lv_area_t a = { ix + x, iy + y, ix + 40, iy + y + 18 };

    lv_draw_label_dsc_init(&d);
    d.color = icol;
    d.font = &ui_font_bold_16;
    d.text = t;
    lv_draw_label(ilayer, &d, &a);
}

static void draw_icon(enum icon ic)
{
    switch (ic) {
    case I_SCOPE:                       /* a spectrum's bars */
        for (int i = 0; i < 8; i++) {
            static const int hh[] = { 6, 10, 8, 22, 28, 14, 9, 5 };

            rect(2 + i * 5, 30 - hh[i], 3, hh[i], 0, 1);
        }
        ln(0, 30, 40, 30, 1);
        break;
    case I_AUDIO:                       /* a waveform */
        for (int i = 0; i < 8; i++) {
            static const int a[] = { 4, 10, 6, 13, 9, 12, 5, 3 };

            ln(2 + i * 5, 15 - a[i], 2 + i * 5, 15 + a[i], 2);
        }
        break;
    case I_VOICE:                       /* a microphone */
        rect(14, 0, 12, 20, 6, 0);
        arc(20, 14, 11, 0, 180, 2);
        ln(20, 25, 20, 30, 2);
        ln(13, 30, 27, 30, 2);
        break;
    case I_METER:                       /* three bars */
        for (int i = 0; i < 3; i++) {
            rect(2, 3 + i * 10, 36, 6, 1, 0);
            rect(2, 3 + i * 10, 10 + i * 8, 6, 1, 1);
        }
        break;
    case I_SWR:                         /* a dip */
        ln(2, 2, 2, 30, 1);
        ln(2, 30, 38, 30, 1);
        ln(4, 4, 14, 14, 2);
        ln(14, 14, 20, 26, 2);
        ln(20, 26, 26, 14, 2);
        ln(26, 14, 37, 4, 2);
        break;
    case I_MEMORY:                      /* a book */
        rect(8, 0, 24, 30, 2, 0);
        for (int y = 7; y < 28; y += 6)
            ln(13, y, 27, y, 2);
        break;
    case I_SCAN:                        /* round arrows */
        arc(20, 15, 12, 200, 340, 3);
        arc(20, 15, 12, 20, 160, 3);
        ln(31, 9, 33, 2, 3);
        ln(9, 21, 7, 28, 3);
        break;
    case I_MPAD:                        /* a note */
        rect(8, 0, 24, 30, 2, 0);
        ln(13, 8, 27, 8, 2);
        ln(13, 15, 27, 15, 2);
        ln(13, 22, 21, 22, 2);
        break;
    case I_RECORD:                      /* a cassette */
        rect(2, 4, 36, 24, 3, 0);
        arc(13, 15, 5, 0, 360, 2);
        arc(27, 15, 5, 0, 360, 2);
        break;
    case I_SET:                         /* a cog */
        arc(20, 15, 9, 0, 360, 4);
        for (int i = 0; i < 4; i++) {
            static const int dx[] = { 0, 13, 9, -9 }, dy[] = { -13, 0, 9, 9 };

            ln(20 + dx[i] * 10 / 13, 15 + dy[i] * 10 / 13, 20 + dx[i], 15 + dy[i], 4);
            ln(20 - dx[i] * 10 / 13, 15 - dy[i] * 10 / 13, 20 - dx[i], 15 - dy[i], 4);
        }
        break;
    case I_DVMEM:
        rect(6, 0, 28, 30, 2, 0);
        text(10, 6, "DV");
        break;
    case I_CS:
        text(9, 6, "CS");
        rect(4, 2, 32, 26, 4, 0);
        break;
    case I_CD:                          /* a list of calls */
        for (int i = 0; i < 4; i++) {
            rect(2, 2 + i * 7, 4, 4, 1, 1);
            ln(10, 4 + i * 7, 38, 4 + i * 7, 2);
        }
        break;
    case I_REPLY:                       /* a reply arrow */
        arc(22, 18, 10, 180, 360, 3);
        ln(32, 18, 32, 28, 3);
        ln(12, 18, 6, 12, 3);
        ln(12, 18, 18, 12, 3);
        break;
    case I_GW:                          /* a cloud */
        arc(14, 20, 8, 90, 270, 3);
        arc(22, 13, 9, 180, 360, 3);
        arc(28, 20, 8, 270, 90, 3);
        ln(14, 28, 28, 28, 3);
        break;
    case I_AVIA:                        /* airplane silhouette */
        ln(20, 2, 20, 28, 3);
        ln(4, 15, 36, 15, 3);
        ln(13, 26, 27, 26, 2);
        break;
    case I_GPS:                         /* a target */
        arc(20, 15, 11, 0, 360, 2);
        arc(20, 15, 4, 0, 360, 4);
        ln(20, 0, 20, 6, 2);
        ln(20, 24, 20, 30, 2);
        ln(5, 15, 11, 15, 2);
        ln(29, 15, 35, 15, 2);
        break;
    case I_DTMF:                        /* a keypad */
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++)
                rect(9 + c * 8, 1 + r * 7, 6, 5, 1, 1);
        break;
    case I_MESH:                        /* 3 interconnected mesh nodes */
        ln(20, 6, 8, 24, 2);
        ln(20, 6, 32, 24, 2);
        ln(8, 24, 32, 24, 2);
        rect(16, 2, 8, 8, 4, 1);
        rect(4, 20, 8, 8, 4, 1);
        rect(28, 20, 8, 8, 4, 1);
        break;
    case I_KEYER:                       /* a paddle from above: two levers, a base */
        rect(4, 20, 32, 10, 2, 1);
        ln(17, 20, 13, 2, 3);
        ln(23, 20, 27, 2, 3);
        break;
    }
}

static void on_icon_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_area_t a;
    int ic = (int)(intptr_t)lv_event_get_user_data(e);

    lv_obj_get_coords(o, &a);
    ilayer = lv_event_get_layer(e);
    ix = a.x1 + (lv_area_get_width(&a) - 40) / 2;
    iy = a.y1 + 10;
    icol = ui_c(lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1) ? UI_FAINT : UI_CYAN);
    draw_icon((enum icon)ic);
}

/* ------------------------------------------------------------ what the pages hold */

enum act { A_NONE, A_SCOPE, A_SET, A_HISTORY, A_GPS, A_MYST, A_KEYER,
           A_AUDIO, A_METER, A_SWR, A_MEMORY, A_SCAN, A_MPAD, A_DVMEM, A_GW, A_ACARS, A_MESHCORE };

struct tile_def {
    const char *name;
    enum icon icon;
    enum act act;
};

static const struct tile_def menu_tiles[2][10] = {
    { { "SCOPE", I_SCOPE, A_SCOPE }, { "AUDIO", I_AUDIO, A_AUDIO }, { "VOICE", I_VOICE, A_NONE },
      { "METER", I_METER, A_METER }, { "SWR", I_SWR, A_SWR }, { "MEMORY", I_MEMORY, A_MEMORY },
      { "SCAN", I_SCAN, A_SCAN }, { "MPAD", I_MPAD, A_MPAD }, { "RECORD", I_RECORD, A_NONE },
      { "SET", I_SET, A_SET } },
    { { "DV MEMORY", I_DVMEM, A_DVMEM }, { "CS", I_CS, A_MYST }, { "CD", I_CD, A_HISTORY },
      { "DV A-RPLY", I_REPLY, A_NONE }, { "DV GW", I_GW, A_GW }, { "ACARS/V2", I_AVIA, A_ACARS },
      { "GPS", I_GPS, A_GPS }, { "DTMF", I_DTMF, A_NONE }, { "MESHCORE", I_MESH, A_MESHCORE },
      { "SET", I_SET, A_SET } },
};
/* in CW, in VOICE's place (stock's: CW has no voice memories, KEYER there) */
static const struct tile_def keyer_tile = { "KEYER", I_KEYER, A_KEYER };

static const struct tile_def *tile_at(int second, int i)
{
    if (!second && i == 2 && (radio.mode == RADIO_CW || radio.mode == RADIO_CWR))
        return &keyer_tile;
    return &menu_tiles[second][i];
}

/* stock's SET groups, in its order; of their settings only Function's
 * REF Adjust (P_FUNC, P_REF), Time Set's UTC offset (P_TIME) and WLAN Set
 * (P_WLAN) are here yet; Battery (P_BATT) is ours */
static const char *const set_groups[] = {
    "Tone Control/TBW", "Function", "My Station", "DV Set", "DV Repeater Monitor Set", "QSO/RX Log",
    "Connectors", "Display", "Time Set", "Bluetooth Set", "WLAN Set", "SD Card", "Others",
    "Battery",                          /* not stock's: charging while on, what the charger measures */
};
#define N_SET ((int)(sizeof set_groups / sizeof set_groups[0]))

#define SET_TONE 0                      /* "Tone Control/TBW": Audio page (P_AUDIO) */
#define SET_FUNC 1                      /* "Function": its page (P_FUNC) */
#define SET_MYST 2                      /* "My Station": its page (P_MYST) */
#define SET_DV   3                      /* "DV Set": its page (P_DVSET) */
#define SET_LOG  5                      /* "QSO/RX Log": opens RX History */
#define SET_DISP 7                      /* "Display": its page (P_DISP) */
#define SET_TIME 8                      /* "Time Set": its page (P_TIME) */
#define SET_BT   9                      /* "Bluetooth Set": its page (P_BT) */
#define SET_WLAN 10                     /* "WLAN Set": its page (P_WLAN, wifi_ui.c) */
#define SET_SD   11                     /* "SD Card": its page (P_SDCARD) */
#define SET_BATT 13                     /* "Battery": its page (P_BATT, battery_ui.c) */

/* the QUICK MENU's items: always available (S-Meter + P.AMP), plus DV items when in DV */
enum { Q_SMETER, Q_PAMP, Q_HISTORY, Q_CALL, Q_N };

/* ------------------------------------------------------------ the pages */

enum page { P_NONE, P_MENU1, P_MENU2, P_SET, P_QUICK, P_GPS, P_TIME, P_FUNC, P_REF, P_WLAN, P_BATT,
            P_MYST, P_KEYER, P_MEM, P_DVMEM, P_SCAN, P_METER, P_SWR, P_APRS, P_ACARS, P_MESHCORE,
            P_AUDIO, P_MPAD, P_DISP, P_DVSET, P_BT, P_SDCARD, P_DVGW, P_SCOPE };
/* the pages that are lists */
#define IS_LIST(p) ((p) == P_SET || (p) == P_QUICK || (p) == P_TIME || (p) == P_FUNC || (p) == P_MYST || \
                    (p) == P_KEYER || (p) == P_AUDIO || (p) == P_MPAD || (p) == P_DISP || \
                    (p) == P_DVSET || (p) == P_BT || (p) == P_SDCARD || (p) == P_SCOPE)
/* the pages whose rows' values the MAIN dial changes (a second touch:
 * on, again: off) */
#define IS_EDIT(p) ((p) == P_TIME || (p) == P_KEYER || (p) == P_AUDIO || (p) == P_DISP || (p) == P_BT || \
                    (p) == P_SCOPE)
#define ROWS 4

static struct {
    enum page at, want;                 /* the page open; the one asked for (P_NONE + close) */
    int close;                          /* asked to close */
    lv_obj_t *root, *page_no;
    int sel, top;                       /* a list's choice and first row shown */
    int dv;                             /* the radio in a digital voice mode */
    int n;                              /* a list's items */
    lv_obj_t *row[ROWS], *row_text[ROWS], *row_value[ROWS], *thumb;
    int list_x;                         /* a list's left edge */
    int edit;                           /* TIME SET: the value being changed by the MAIN dial */
} pg;

static lv_obj_t *note;
static TickType_t note_at;

void menu_ui_note(const char *t)
{
    menu_ui_note_in(t, UI_CYAN);
}

void menu_ui_note_in(const char *t, uint32_t colour)
{
    if (note)
        lv_obj_delete(note);
    note = ui_box(lv_layer_top(), 0, 0, 280, 44);
    ui_panel_style(note, 8, UI_PANEL, UI_PANEL_HI, colour);
    lv_obj_t *l = ui_text(note, &ui_font_bold_16, UI_FG, t);
    lv_obj_center(l);
    lv_obj_align(note, LV_ALIGN_CENTER, 0, 0);
    note_at = xTaskGetTickCount();
}

static void want(enum page p)
{
    pg.want = p;
}

static void close_all(void)
{
    pg.close = 1;
}

static void act(enum act a, const char *name)
{
    char t[40];

    switch (a) {
    case A_SCOPE: pg.sel = pg.top = 0; want(P_SCOPE); break;
    case A_SET: pg.sel = pg.top = 0; want(P_SET); break;
    case A_HISTORY: close_all(); call_ui_history_open(); break;
    case A_GPS: want(P_GPS); break;
    case A_MYST: pg.sel = pg.top = 0; want(P_MYST); break;
    case A_KEYER: pg.sel = pg.top = 0; want(P_KEYER); break;
    case A_AUDIO: pg.sel = pg.top = 0; want(P_AUDIO); break;
    case A_METER: want(P_METER); break;
    case A_SWR: want(P_SWR); break;
    case A_MEMORY: want(P_MEM); break;
    case A_DVMEM: want(P_DVMEM); break;
    case A_SCAN: want(P_SCAN); break;
    case A_MPAD: pg.sel = pg.top = 0; want(P_MPAD); break;
    case A_GW: want(P_DVGW); break;
    case A_ACARS: want(P_ACARS); break;
    case A_MESHCORE: want(P_MESHCORE); break;
    default:
        lv_snprintf(t, sizeof t, "%s: not yet", name);
        menu_ui_note(t);
        break;
    }
}

static void on_tile(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    const struct tile_def *d = tile_at(pg.at == P_MENU2, i);

    act(d->act, d->name);
}

static void on_page_no(lv_event_t *e)
{
    want((int)(intptr_t)lv_event_get_user_data(e) ? P_MENU2 : P_MENU1);
}

static void on_return(lv_event_t *e)
{
    (void)e;
    if (pg.at == P_TIME || pg.at == P_FUNC || pg.at == P_MYST || pg.at == P_DISP ||
        pg.at == P_DVSET || pg.at == P_BT || pg.at == P_SDCARD)
        want(P_SET);
    else if (pg.at == P_SET || pg.at == P_KEYER || pg.at == P_AUDIO || pg.at == P_MPAD)
        want(P_MENU1);
    else
        close_all();
}

/* everything under the status bar, with a title bar */
static lv_obj_t *frame(int x, const char *title)
{
    lv_obj_t *root = ui_box(lv_layer_top(), x, TOP, LV_HOR_RES - x, LV_VER_RES - TOP), *bar, *l;

    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root, ui_c(UI_BG0), 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);       /* touches stop here */
    if (x)
        lv_obj_set_style_border_side(root, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(root, x ? 1 : 0, 0);
    lv_obj_set_style_border_color(root, ui_c(UI_CYAN), 0);
    bar = ui_box(root, 0, 0, LV_HOR_RES - x, BAR_H);
    ui_panel_style(bar, 0, UI_PANEL, UI_PANEL_HI, UI_EDGE);
    l = ui_text(bar, &ui_font_bold_16, UI_FG, title);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    pg.page_no = ui_text(bar, &ui_font_semi_14, UI_FG, "");
    lv_obj_align(pg.page_no, LV_ALIGN_RIGHT_MID, -10, 0);
    return root;
}

/* a key with the popups' look, @cb on a touch */
static lv_obj_t *key(lv_obj_t *parent, int x, int y, int w, int h, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *k = ui_box(parent, x, y, w, h);

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, cb, LV_EVENT_CLICKED, arg);
    return k;
}

/* the GPS page's EXIT: back to the MENU page it came from */
static void gps_exit(void)
{
    want(P_MENU2);
}

static void build_gps(void)
{
    pg.root = frame(0, "GPS");
    gps_ui_build(pg.root, BAR_H, gps_exit);
}

/* the REF ADJUST page's return: back to FUNCTION */
static void ref_exit(void)
{
    want(P_FUNC);
}

static void build_ref(void)
{
    pg.root = frame(0, "REF ADJUST");
    refcal_ui_build(pg.root, BAR_H, ref_exit);
}

/* the WLAN SET page's return: back to SET */
static void wlan_exit(void)
{
    want(P_SET);
}

static void build_wlan(void)
{
    pg.root = frame(0, "WLAN SET");
    wifi_ui_build(pg.root, BAR_H, wlan_exit);
}

static void build_batt(void)
{
    pg.root = frame(0, "BATTERY");
    battery_ui_build(pg.root, BAR_H, wlan_exit);       /* its return: back to SET too */
}

static void menu1_exit(void)
{
    want(P_MENU1);
}

static void build_mem(int dv_only)
{
    pg.root = frame(0, dv_only ? "DV MEMORY" : "MEMORY");
    mem_ui_build(pg.root, BAR_H, dv_only, dv_only ? gps_exit : menu1_exit, close_all);
}

static void build_scan(void)
{
    pg.root = frame(0, "SCAN");
    scan_ui_build(pg.root, BAR_H, menu1_exit);
}

static void open_wlan_page(void)
{
    want(P_WLAN);
}

static void build_dvgw(void)
{
    pg.root = ui_box(lv_layer_top(), 0, TOP, LV_HOR_RES, LV_VER_RES - TOP);
    lv_obj_set_style_bg_opa(pg.root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pg.root, ui_c(UI_BG0), 0);
    lv_obj_add_flag(pg.root, LV_OBJ_FLAG_CLICKABLE);
    dvgw_ui_build(pg.root, close_all, open_wlan_page);
}

static void build_meter(void)
{
    pg.root = frame(0, "METER");
    meter_ui_build(pg.root, BAR_H, menu1_exit);
}

static void build_swr(void)
{
    pg.root = frame(0, "SWR ANALYZER");
    swr_ui_build(pg.root, BAR_H, menu1_exit);
}

static void build_aprs(void)
{
    pg.root = frame(0, "APRS CARTE (OSM)");
    aprs_ui_build(pg.root, BAR_H, close_all);
}

static void build_acars(void)
{
    pg.root = frame(0, "ACARS / VDL2 AVIATION");
    acars_ui_build(pg.root, BAR_H, close_all);
}

static void build_meshcore(void)
{
    pg.root = frame(0, "MESHCORE WI-FI (868 MHz)");
    meshcore_ui_build(pg.root, BAR_H, close_all);
}

static void build_menu(int second)
{
    pg.root = frame(0, "MENU");
    for (int i = 0; i < 10; i++) {
        const struct tile_def *d = tile_at(second, i);
        lv_obj_t *t = key(pg.root, 6 + (i % 5) * 94, BAR_H + 6 + (i / 5) * 88, 88, 82, on_tile,
                          (void *)(intptr_t)i), *l;

        if (d->act == A_NONE) {         /* not there yet: dim, as stock's DTMF without a mic */
            ui_tile_style(t, UI_TILE_OFF);
            lv_obj_add_flag(t, LV_OBJ_FLAG_USER_1);
        }
        lv_obj_add_event_cb(t, on_icon_draw, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)d->icon);
        l = ui_text(t, lv_strlen(d->name) > 7 ? &ui_font_semi_14 : &ui_font_bold_16,
                    d->act == A_NONE ? UI_FAINT : UI_FG, d->name);     /* "DV A-RPLY" fits */
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -6);
    }
    /* the page numbers, a touch each, and the return key */
    for (int p = 0; p < 2; p++) {
        lv_obj_t *c = ui_box(pg.root, 170 + p * 100, 210, 34, 34), *l;

        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(c, ui_c(p == second ? UI_FG : UI_FAINT), 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(c, 12);
        lv_obj_add_event_cb(c, on_page_no, LV_EVENT_CLICKED, (void *)(intptr_t)p);
        l = ui_text(c, &ui_font_bold_18, p == second ? UI_BG0 : UI_DIM, p ? "2" : "1");
        lv_obj_center(l);
    }
    ui_return_icon(key(pg.root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, 210, UI_POPUP_RETURN_W,
                       UI_POPUP_RETURN_H, on_return, 0));
}

/* ---- the lists (SET, QUICK MENU): four rows, the up / down / return column */

static void list_move(int by)
{
    pg.sel += by;
    if (pg.sel >= pg.n)
        pg.sel = pg.n - 1;
    if (pg.sel < 0)
        pg.sel = 0;
    /* a page of four at a time, as stock */
    pg.top = pg.sel / ROWS * ROWS;
}

static const char *quick_name(int i)
{
    static const char *const qn[Q_N] = { "Style S-Metre", "P.AMP / ATT", "RX History", "Call Display" };

    return (unsigned)i < Q_N ? qn[i] : "";
}

/* ------------------------------------------------------------ My Station */

/* SET > My Station: who we are on the air, kept in the settings. The call
 * sign (and D-STAR's note to it) goes out in D-STAR, M17 and YSF; the IDs in
 * DMR, NXDN and P25. Not set (empty, 0): those modes do not transmit
 * (menu_ui_tx_missing). */
enum { MY_CALL, MY_NOTE, MY_DMR, MY_NXDN, MY_P25, MY_N };
static const char *const my_names[MY_N] = {
    "My Call Sign", "My Call Note (D-STAR)", "DMR ID", "NXDN ID", "P25 Unit ID",
};
static const uint32_t my_max[MY_N] = { 0, 0, 16776415, 65519, 16777215 };
static int my_editing;                  /* the row whose entry is open */

static uint32_t my_id(const struct settings *s, int i)
{
    return i == MY_DMR ? s->dmr_id : i == MY_NXDN ? s->nxdn_id : s->p25_id;
}

/* the row's value as shown: "VA3BPF", "3027527"; "-" not set */
static void my_value(char *t, int size, int i)
{
    struct settings s;

    settings_get(&s);
    if (i == MY_CALL || i == MY_NOTE)
        lv_snprintf(t, size, "%s", (i == MY_CALL ? s.my_call : s.my_note)[0]
                    ? (i == MY_CALL ? s.my_call : s.my_note) : "-");
    else if (my_id(&s, i))
        lv_snprintf(t, size, "%lu", (unsigned long)my_id(&s, i));
    else
        lv_snprintf(t, size, "-");
}

/* the entry's ENT: the value kept, if it may be */
static void my_done(const char *text)
{
    struct settings s;
    int i = my_editing, n = 0;
    char t[48];

    settings_get(&s);
    if (i == MY_CALL || i == MY_NOTE) {
        char *to = i == MY_CALL ? s.my_call : s.my_note;
        int size = i == MY_CALL ? (int)sizeof s.my_call : (int)sizeof s.my_note;

        while (text[n] && n < size - 1) {
            to[n] = text[n];
            n++;
        }
        while (n > 0 && to[n - 1] == ' ')       /* no spaces at the end */
            n--;
        while (n < size)
            to[n++] = 0;
    } else {
        uint32_t v = 0;

        for (; text[n]; n++)
            v = v * 10 + (uint32_t)(text[n] - '0');
        if (n && (v < 1 || v > my_max[i] || n > 8)) {
            lv_snprintf(t, sizeof t, "%s: 1 .. %lu", my_names[i], (unsigned long)my_max[i]);
            menu_ui_note(t);
            return;
        }
        if (i == MY_DMR)
            s.dmr_id = v;
        else if (i == MY_NXDN)
            s.nxdn_id = (uint16_t)v;
        else
            s.p25_id = v;
    }
    settings_set(&s);
}

static void my_open(int i)
{
    struct settings s;
    char t[12];

    settings_get(&s);
    my_editing = i;
    if (i == MY_CALL || i == MY_NOTE) {
        ui_entry_open(i == MY_CALL ? "MY CALL SIGN" : "MY CALL NOTE", UI_ENTRY_CALL,
                      i == MY_CALL ? s.my_call : s.my_note, i == MY_CALL ? 8 : 4, my_done);
    } else {
        if (my_id(&s, i))
            lv_snprintf(t, sizeof t, "%lu", (unsigned long)my_id(&s, i));
        else
            t[0] = 0;
        ui_entry_open(my_names[i], UI_ENTRY_DIGITS, t, i == MY_NXDN ? 5 : 8, my_done);
    }
}

const char *menu_ui_tx_missing(int mode)
{
    struct settings s;

    settings_get(&s);
    switch (mode) {
    case RADIO_DV: case RADIO_M17: case RADIO_YSF: case RADIO_APRS:
        return s.my_call[0] ? 0 : "MY CALL";
    case RADIO_DMR:
        return s.dmr_id ? 0 : "DMR ID";
    case RADIO_NXDN48: case RADIO_NXDN96:
        return s.nxdn_id ? 0 : "NXDN ID";
    case RADIO_P25:
        return s.p25_id ? 0 : "P25 ID";
    default:
        return 0;
    }
}

/* ------------------------------------------------------------ KEYER SET */

/* MENU > KEYER (CW): the keyer's settings (drivers/radio.c radio_key, our
 * DSP's dsp/keyer.c), as stock's KEYER SET; the MAIN dial changes the
 * chosen one, saved at once. KEY SPEED and CW PITCH are MULTI's, BK-IN
 * FUNCTION's, its delay MULTI's. */
enum { K_TYPE, K_POLARITY, K_MODE, K_RATIO, K_RISE, K_SIDE, K_N };
static const char *const key_names[K_N] = {
    "Key Type", "Paddle Polarity", "Keyer Type", "Dot/Dash Ratio", "Rise Time", "Side Tone Level",
};

static void key_value(char *t, int size, int i)
{
    static const char *const types[] = { "ELEC-KEY", "BUG-KEY", "STRAIGHT" };
    const struct radio_keyer *k = &radio_key;

    switch (i) {
    case K_TYPE: lv_snprintf(t, size, "%s", types[k->type]); break;
    case K_POLARITY: lv_snprintf(t, size, "%s", k->reverse ? "Reverse" : "Normal"); break;
    case K_MODE: lv_snprintf(t, size, "%s", k->iambic_a ? "Iambic A" : "Iambic B"); break;
    case K_RATIO: lv_snprintf(t, size, "1:1:%d.%d", k->ratio10 / 10, k->ratio10 % 10); break;
    case K_RISE: lv_snprintf(t, size, "%dms", k->rise_ms); break;
    default: lv_snprintf(t, size, "%d%%", k->side); break;
    }
}

static int keep(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* the MAIN dial on row @i: @steps */
static void key_move(int i, int steps)
{
    struct radio_keyer *k = &radio_key;

    switch (i) {
    case K_TYPE: k->type = keep(k->type + steps, 0, 2); break;
    case K_POLARITY: k->reverse = steps > 0; break;
    case K_MODE: k->iambic_a = steps < 0; break;
    case K_RATIO: k->ratio10 = keep(k->ratio10 + steps, 28, 45); break;
    case K_RISE: k->rise_ms = keep(k->rise_ms + 2 * steps, 2, 8); break;
    default: k->side = keep(k->side + steps, 0, 100); break;
    }
    radio_ui_keyer_save();
}

/* ------------------------------------------------------------ AUDIO / DISPLAY / DV SET / BT / MPAD / SD */

enum { AU_OUT, AU_WFM, AU_BT_VOL, AU_MIC, AU_COMP_ON, AU_COMP_LVL, AU_N };
static const char *const au_names[AU_N] = {
    "Sortie Audio", "WFM Stereo/Mono", "Volume BT", "Gain Micro", "COMP (SSB)", "Niveau COMP",
};
static const char *const au_outs[4] = { "Auto", "HP", "Bluetooth", "Les deux" };

static void audio_value(char *t, int size, int i)
{
    switch (i) {
    case AU_OUT:     lv_snprintf(t, size, "%s", au_outs[radio_audio_out & 3]); break;
    case AU_WFM:     lv_snprintf(t, size, "%s", radio_wfm_mono ? "Mono" : "Stereo"); break;
    case AU_BT_VOL:  lv_snprintf(t, size, "%d%%", radio.bt_volume * 100 / 255); break;
    case AU_MIC:     lv_snprintf(t, size, "%d%%", radio_mic_gain); break;
    case AU_COMP_ON: lv_snprintf(t, size, "%s", radio_comp_on ? "ON" : "OFF"); break;
    default:         lv_snprintf(t, size, "%d", radio_comp_level); break;
    }
}

static void audio_move(int i, int steps)
{
    struct settings s;

    settings_get(&s);
    switch (i) {
    case AU_OUT:
        radio_audio_out = (radio_audio_out + (steps > 0 ? 1 : 3)) & 3;
        s.audio_out = (uint8_t)radio_audio_out;
        break;
    case AU_WFM:
        radio_wfm_mono = steps > 0 ? 1 : 0;
        s.wfm_mono = (uint8_t)radio_wfm_mono;
        break;
    case AU_BT_VOL: {
        int pct = keep(radio.bt_volume * 100 / 255 + steps * 5, 0, 100);
        int raw = pct * 255 / 100;
        radio_want_bt_volume = raw;
        s.bt_af = (uint8_t)raw;
        break;
    }
    case AU_MIC:
        radio_mic_gain = keep(radio_mic_gain + steps * 5, 0, 100);
        s.mic_gain = (uint8_t)radio_mic_gain;
        s.multi_saved = 1;
        break;
    case AU_COMP_ON:
        radio_comp_on = steps > 0 ? 1 : 0;
        s.comp_on = (uint8_t)radio_comp_on;
        break;
    default:
        radio_comp_level = keep(radio_comp_level + steps, 0, 10);
        s.comp = (uint8_t)radio_comp_level;
        s.multi_saved = 1;
        break;
    }
    settings_set(&s);
}

enum { SC_PAL, SC_COL, SC_LINE, SC_PEAK, SC_SPEED, SC_REF, SC_RATIO, SC_VIEW, SC_EXPD, SC_N };
static const char *const sc_names[SC_N] = {
    "Palette Waterfall", "Couleur Spectre", "Style Spectre", "Peak Hold",
    "Vitesse Waterfall", "Niveau REF (dB)", "Taille Waterfall", "Vue Spectre", "Spectre EXPD",
};

static void scope_cfg_value(char *t, int size, int i)
{
    static const char *const pals[6]  = { "Icom Bleu", "Feu", "Arc-en-ciel", "Vert", "Ambre", "N&B" };
    static const char *const cols[6]  = { "Gris Icom", "Cyan", "Vert", "Ambre", "Bleu", "Blanc" };
    static const char *const spd[3]   = { "Rapide", "Moyen", "Lent" };
    static const char *const rat[3]   = { "50 / 50", "Grand WF", "Grand Spec" };
    static const char *const views[3] = { "SP+WF", "SPEC", "WF" };
    struct settings s;

    settings_get(&s);
    switch (i) {
    case SC_PAL:   lv_snprintf(t, size, "%s", pals[s.scope_wf_pal % 6]); break;
    case SC_COL:   lv_snprintf(t, size, "%s", cols[s.scope_spec_col % 6]); break;
    case SC_LINE:  lv_snprintf(t, size, "%s", s.scope_spec_line ? "Ligne" : "Rempli"); break;
    case SC_PEAK:  lv_snprintf(t, size, "%s", s.scope_peak_off ? "OFF" : "ON"); break;
    case SC_SPEED: lv_snprintf(t, size, "%s", spd[s.scope_wf_speed % 3]); break;
    case SC_REF:   lv_snprintf(t, size, "%+d dB", (int)s.scope_ref_db); break;
    case SC_RATIO: lv_snprintf(t, size, "%s", rat[s.scope_wf_ratio % 3]); break;
    case SC_VIEW:  lv_snprintf(t, size, "%s", views[s.scope_view % 3]); break;
    default:       lv_snprintf(t, size, "%s", s.scope_expd ? "Agrandir" : "Normal"); break;
    }
}

static void scope_cfg_move(int i, int steps)
{
    struct settings s;
    int d = steps > 0 ? 1 : -1;

    settings_get(&s);
    switch (i) {
    case SC_PAL:   s.scope_wf_pal    = (uint8_t)((s.scope_wf_pal + (d > 0 ? 1 : 5)) % 6); break;
    case SC_COL:   s.scope_spec_col  = (uint8_t)((s.scope_spec_col + (d > 0 ? 1 : 5)) % 6); break;
    case SC_LINE:  s.scope_spec_line = !s.scope_spec_line; break;
    case SC_PEAK:  s.scope_peak_off  = !s.scope_peak_off; break;
    case SC_SPEED: s.scope_wf_speed  = (uint8_t)((s.scope_wf_speed + (d > 0 ? 1 : 2)) % 3); break;
    case SC_REF:   s.scope_ref_db    = (int8_t)keep((int)s.scope_ref_db + steps * 2, -20, 20); break;
    case SC_RATIO: s.scope_wf_ratio  = (uint8_t)((s.scope_wf_ratio + (d > 0 ? 1 : 2)) % 3); break;
    case SC_VIEW:  s.scope_view      = (uint8_t)((s.scope_view + (d > 0 ? 1 : 2)) % 3); break;
    default:       s.scope_expd      = !s.scope_expd; break;
    }
    settings_set(&s);
}

enum { DP_SMETER, DP_NEEDLE, DP_BL_MODE, DP_BL_LVL, DP_CALL, DP_SCOPE_VIEW, DP_SCOPE_EXPD, DP_N };
static const char *const disp_names[DP_N] = {
    "Style S-Metre", "Aiguille 990", "Retro-eclairage", "Luminosite",
    "Affichage Appel", "Vue Spectre", "Spectre EXPD",
};
static const char *const smeter_names[4] = { "Icom", "TS-990S Ivoire", "TS-990S Ambre", "TS-990S Nuit" };
static const char *const needle_names[3] = { "Noire+Rouge", "Noire", "Rouge" };

static void disp_value(char *t, int size, int i)
{
    static const char *const views[3] = { "SP+WF", "SPEC", "WF" };
    struct settings s;

    settings_get(&s);
    switch (i) {
    case DP_SMETER:     lv_snprintf(t, size, "%s", smeter_names[s.smeter_style & 3]); break;
    case DP_NEEDLE:     lv_snprintf(t, size, "%s", needle_names[s.smeter_needle % 3]); break;
    case DP_BL_MODE:    lv_snprintf(t, size, "%s", s.bl_manual ? "Manuel" : "Auto"); break;
    case DP_BL_LVL:     lv_snprintf(t, size, "%d%%", s.bl_level ? s.bl_level : 60); break;
    case DP_CALL:       lv_snprintf(t, size, "%s", call_ui_show_name(call_ui_show())); break;
    case DP_SCOPE_VIEW: lv_snprintf(t, size, "%s", views[s.scope_view % 3]); break;
    default:            lv_snprintf(t, size, "%s", s.scope_expd ? "Agrandir" : "Normal"); break;
    }
}

static void disp_move(int i, int steps)
{
    struct settings s;

    settings_get(&s);
    switch (i) {
    case DP_SMETER:
        s.smeter_style = (uint8_t)((s.smeter_style + (steps > 0 ? 1 : 3)) & 3);
        break;
    case DP_NEEDLE:
        s.smeter_needle = (uint8_t)((s.smeter_needle + (steps > 0 ? 1 : 2)) % 3);
        break;
    case DP_BL_MODE:
        s.bl_manual = steps > 0 ? 1 : 0;
        if (s.bl_manual && !s.bl_level)
            s.bl_level = 60;
        break;
    case DP_BL_LVL: {
        int cur = s.bl_level ? s.bl_level : 60;
        s.bl_manual = 1;
        s.bl_level = (uint8_t)keep(cur + steps * 5, 10, 100);
        break;
    }
    case DP_CALL:
        call_ui_set_show((call_ui_show() + (steps > 0 ? 1 : CALL_SHOW_N - 1)) % CALL_SHOW_N);
        return;
    case DP_SCOPE_VIEW:
        s.scope_view = (uint8_t)((s.scope_view + (steps > 0 ? 1 : 2)) % 3);
        break;
    default:
        s.scope_expd = steps > 0 ? 1 : 0;
        break;
    }
    settings_set(&s);
}

enum { DV_FOLLOW, DV_DMO, DV_CALL, DV_MYST, DV_N };
static const char *const dv_names[DV_N] = {
    "TETRA Call-Follow", "TETRA Mode", "Affichage Appel", "Mon Indicatif (CS)",
};

static void dv_value(char *t, int size, int i)
{
    struct tetra_status st;

    tetra_mode_get_status(&st);
    switch (i) {
    case DV_FOLLOW: lv_snprintf(t, size, "%s", st.follow_en ? "ON" : "OFF"); break;
    case DV_DMO:    lv_snprintf(t, size, "%s", st.dmo_only ? "DMO seul" : "TMO+DMO"); break;
    case DV_CALL:   lv_snprintf(t, size, "%s", call_ui_show_name(call_ui_show())); break;
    default:        lv_snprintf(t, size, ">"); break;
    }
}

enum { BT_PWR, BT_OUT, BT_VOL, BT_ST, BT_N };
static const char *const bt_names[BT_N] = {
    "Bluetooth", "Sortie Audio", "Volume BT", "Etat",
};

static void bt_value(char *t, int size, int i)
{
    switch (i) {
    case BT_PWR: lv_snprintf(t, size, "%s", bt.on ? "ON" : "OFF"); break;
    case BT_OUT: lv_snprintf(t, size, "%s", au_outs[radio_audio_out & 3]); break;
    case BT_VOL: lv_snprintf(t, size, "%d%%", radio.bt_volume * 100 / 255); break;
    default:     lv_snprintf(t, size, "%s", !bt.on ? "Eteint" : bt.connected ? "Connecte" : "En attente"); break;
    }
}

static void bt_move(int i, int steps)
{
    if (i == BT_PWR) {
        if (steps > 0 && !bt.on)
            bt_start();
        else if (steps < 0 && bt.on)
            bt_stop();
    } else if (i == BT_OUT) {
        audio_move(AU_OUT, steps);
    } else if (i == BT_VOL) {
        audio_move(AU_BT_VOL, steps);
    }
}

enum { SD_INFO, SD_MEMS, SD_HIST, SD_RELOAD, SD_SAVE, SD_N };
static const char *const sd_names[SD_N] = {
    "Carte SD", "Memoires", "Historique RX", "Recharger MEMORY.BIN", "Sauvegarder MEMORY.BIN",
};

static void sd_value(char *t, int size, int i)
{
    switch (i) {
    case SD_INFO:   lv_snprintf(t, size, "%s", card_info[0] ? card_info : "-"); break;
    case SD_MEMS:   lv_snprintf(t, size, "%d ch / %d z", mem_count(), mem_zone_count()); break;
    case SD_HIST:   lv_snprintf(t, size, "%d appels", call_log_count()); break;
    case SD_RELOAD: lv_snprintf(t, size, "EXEC"); break;
    default:        lv_snprintf(t, size, "EXEC"); break;
    }
}

#define MPAD_N 6                        /* row 0: Save current VFO; rows 1..5: M1..M5 */

static void mpad_row(int i, char *name, int nsz, char *val, int vsz)
{
    struct settings s;

    settings_get(&s);
    if (i == 0) {
        lv_snprintf(name, nsz, "+ Memoriser VFO (M%d)", (s.mpad_next % 5) + 1);
        val[0] = 0;
        return;
    }
    int slot = i - 1;
    uint32_t hz = s.mpad_hz[slot];
    int mode = s.mpad_mode[slot] ? s.mpad_mode[slot] - 1 : 0;

    if (hz) {
        lv_snprintf(name, nsz, "M%d  %lu.%03lu.%02lu MHz", slot + 1,
                    (unsigned long)(hz / 1000000u), (unsigned long)(hz / 1000u % 1000u),
                    (unsigned long)(hz % 1000u / 10u));
        lv_snprintf(val, vsz, "%s", mem_mode_name(mode));
    } else {
        lv_snprintf(name, nsz, "M%d  (vide)", slot + 1);
        val[0] = 0;
    }
}

static void list_open(int i)
{
    char t[48];

    if (pg.at == P_AUDIO && (i == AU_OUT || i == AU_WFM || i == AU_COMP_ON)) {
        if (i == AU_OUT)
            audio_move(AU_OUT, 1);
        else if (i == AU_WFM)
            audio_move(AU_WFM, radio_wfm_mono ? -1 : 1);
        else
            audio_move(AU_COMP_ON, radio_comp_on ? -1 : 1);
        return;
    }
    if (pg.at == P_SCOPE && i != SC_REF) {
        scope_cfg_move(i, 1);
        return;
    }
    if (pg.at == P_DISP && i != DP_BL_LVL) {
        struct settings s;

        settings_get(&s);
        if (i == DP_SMETER)
            disp_move(DP_SMETER, 1);
        else if (i == DP_NEEDLE)
            disp_move(DP_NEEDLE, 1);
        else if (i == DP_BL_MODE)
            disp_move(DP_BL_MODE, s.bl_manual ? -1 : 1);
        else if (i == DP_CALL)
            disp_move(DP_CALL, 1);
        else if (i == DP_SCOPE_VIEW)
            disp_move(DP_SCOPE_VIEW, 1);
        else
            disp_move(DP_SCOPE_EXPD, s.scope_expd ? -1 : 1);
        return;
    }
    if (pg.at == P_BT && i != BT_VOL) {
        if (i == BT_PWR) {
            if (bt.on)
                bt_stop();
            else
                bt_start();
        } else if (i == BT_OUT) {
            audio_move(AU_OUT, 1);
        }
        return;
    }
    if (IS_EDIT(pg.at)) {               /* the MAIN dial changes the value, or stops */
        pg.edit = !pg.edit;
        return;
    }
    if (pg.at == P_DVSET) {
        struct settings s;
        struct tetra_status st;

        settings_get(&s);
        tetra_mode_get_status(&st);
        if (i == DV_FOLLOW) {
            int on = !st.follow_en;
            tetra_mode_set_follow(on);
            s.tetra_nofollow = !on;
            settings_set(&s);
        } else if (i == DV_DMO) {
            int dmo = !st.dmo_only;
            tetra_mode_set_dmo_only(dmo);
            s.tetra_dmo = (uint8_t)dmo;
            settings_set(&s);
        } else if (i == DV_CALL) {
            call_ui_set_show((call_ui_show() + 1) % CALL_SHOW_N);
        } else {
            pg.sel = pg.top = 0;
            want(P_MYST);
        }
        return;
    }
    if (pg.at == P_SDCARD) {
        if (i == SD_RELOAD) {
            mem_request_reload();
            menu_ui_note("Rechargement MEMORY.BIN...");
        } else if (i == SD_SAVE) {
            mem_request_save();
            menu_ui_note("Sauvegarde MEMORY.BIN...");
        }
        return;
    }
    if (pg.at == P_MPAD) {
        struct settings s;

        settings_get(&s);
        if (i == 0) {
            int slot = s.mpad_next % 5;

            s.mpad_hz[slot] = radio.hz;
            s.mpad_mode[slot] = (uint8_t)(radio.mode + 1);
            s.mpad_next = (uint8_t)((slot + 1) % 5);
            settings_set(&s);
            lv_snprintf(t, sizeof t, "VFO memorise dans M%d", slot + 1);
            menu_ui_note(t);
        } else {
            int slot = i - 1;
            uint32_t hz = s.mpad_hz[slot];
            int mode = s.mpad_mode[slot] ? s.mpad_mode[slot] - 1 : RADIO_FM;

            if (hz && radio_can_tune(hz)) {
                scan_stop();
                mem_clear_active();
                radio_request(hz, mode);
                close_all();
            } else {
                menu_ui_note("Emplacement vide");
            }
        }
        return;
    }
    if (pg.at == P_FUNC) {              /* REF Adjust; RDS ON/OFF, in place */
        if (i == 0) {
            want(P_REF);
        } else {
            struct settings s;

            settings_get(&s);
            s.rds_off = !s.rds_off;
            settings_set(&s);
        }
        return;
    }
    if (pg.at == P_MYST) {
        my_open(i);
        return;
    }
    if (pg.at == P_SET) {
        if (i == SET_WLAN || i == SET_BATT) {
            want(i == SET_WLAN ? P_WLAN : P_BATT);
            return;
        }
        if (i == SET_LOG) {
            close_all();
            call_ui_history_open();
            return;
        }
        if (i == SET_TONE || i == SET_TIME || i == SET_FUNC || i == SET_MYST ||
            i == SET_DV || i == SET_DISP || i == SET_BT || i == SET_SD) {
            pg.sel = pg.top = 0;
            want(i == SET_TONE ? P_AUDIO : i == SET_TIME ? P_TIME : i == SET_FUNC ? P_FUNC
                 : i == SET_MYST ? P_MYST : i == SET_DV ? P_DVSET : i == SET_DISP ? P_DISP
                 : i == SET_BT ? P_BT : P_SDCARD);
            return;
        }
        lv_snprintf(t, sizeof t, "%s: not yet", set_groups[i]);
        menu_ui_note(t);
        return;
    }
    if (i == Q_SMETER) {
        disp_move(DP_SMETER, 1);
    } else if (i == Q_PAMP) {
        if (radio.rx && radio_func_ok(RADIO_FUNC_PREAMP, radio.mode)) {
            if (radio_band_is_vuhf())
                radio_want_preamp = radio.preamp <= RADIO_PAMP2 ? RADIO_PAMP_OFF : RADIO_PAMP1;
            else
                radio_want_preamp = (radio.preamp + 1) % RADIO_PREAMPS;
        }
    } else if (i == Q_HISTORY) {
        close_all();
        call_ui_history_open();
    } else if (i == Q_CALL) {           /* OFF -> LINE -> CARD, in place */
        call_ui_set_show((call_ui_show() + 1) % CALL_SHOW_N);
    }
}

static void on_row(lv_event_t *e)
{
    int i = pg.top + (int)(intptr_t)lv_event_get_user_data(e);

    if (i >= pg.n)
        return;
    if (i == pg.sel)
        list_open(i);                   /* a second touch opens it */
    else
        pg.sel = i, pg.edit = 0;
}

static void on_up(lv_event_t *e)
{
    (void)e;
    list_move(-1);
}

static void on_down(lv_event_t *e)
{
    (void)e;
    list_move(1);
}

static void build_list(enum page p)
{
    int x = p == P_QUICK ? 52 : 0, w = LV_HOR_RES - x - 66, rh = (LV_VER_RES - TOP - BAR_H) / ROWS;
    lv_obj_t *k;

    pg.list_x = x;
    pg.root = frame(x, p == P_QUICK ? "QUICK MENU" : p == P_TIME ? "TIME SET"
                       : p == P_FUNC ? "FUNCTION" : p == P_MYST ? "MY STATION"
                       : p == P_KEYER ? "KEYER SET" : p == P_AUDIO ? "AUDIO"
                       : p == P_MPAD ? "MEMO PAD" : p == P_DISP ? "DISPLAY"
                       : p == P_DVSET ? "DV SET" : p == P_BT ? "BLUETOOTH SET"
                       : p == P_SDCARD ? "SD CARD" : p == P_SCOPE ? "SCOPE / WATERFALL" : "SET");
    pg.n = p == P_QUICK ? (pg.dv ? Q_N : 2) : p == P_TIME ? 1 : p == P_FUNC ? 2
         : p == P_MYST ? MY_N : p == P_KEYER ? K_N : p == P_AUDIO ? AU_N
         : p == P_MPAD ? MPAD_N : p == P_DISP ? DP_N : p == P_DVSET ? DV_N
         : p == P_BT ? BT_N : p == P_SDCARD ? SD_N : p == P_SCOPE ? SC_N : N_SET;
    for (int r = 0; r < ROWS; r++) {
        lv_obj_t *b = ui_box(pg.root, 0, BAR_H + r * rh, w, rh);

        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_border_color(b, ui_c(UI_EDGE), 0);
        lv_obj_set_style_bg_color(b, ui_c(0x0E6A80), 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)r);
        pg.row[r] = b;
        pg.row_text[r] = ui_text(b, &ui_font_bold_18, UI_FG, "");
        lv_obj_align(pg.row_text[r], LV_ALIGN_LEFT_MID, 14, 0);
        pg.row_value[r] = ui_text(b, &ui_font_bold_16, UI_CYAN, "");
        lv_obj_align(pg.row_value[r], LV_ALIGN_RIGHT_MID, -14, 0);
    }
    pg.thumb = ui_box(pg.root, w - 4, BAR_H, 3, 10);    /* where the page is in the list */
    lv_obj_set_style_bg_opa(pg.thumb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pg.thumb, ui_c(UI_DIM), 0);
    k = key(pg.root, w + 6, BAR_H + 4, 56, 84, on_up, 0);
    lv_obj_center(ui_text(k, &ui_font_bold_28, UI_FG, "\xE2\x96\xB2"));
    k = key(pg.root, w + 6, BAR_H + 94, 56, 84, on_down, 0);
    lv_obj_center(ui_text(k, &ui_font_bold_28, UI_FG, "\xE2\x96\xBC"));
    ui_return_icon(key(pg.root, w + 6, LV_VER_RES - TOP - 42, 56, 38, on_return, 0));
}

/* the UTC offset, quarter hours, as "UTC-05:00" */
static void offset_text(char *t, int size, int q)
{
    int m = q < 0 ? -q * 15 : q * 15;

    lv_snprintf(t, size, "UTC%c%02d:%02d", q < 0 ? '-' : '+', m / 60, m % 60);
}

static int utc_offset(void)
{
    struct settings s;

    settings_get(&s);
    return s.utc_offset_q;
}

/* the MAIN dial while TIME SET's value is being changed: @steps quarter hours */
static void offset_move(int steps)
{
    struct settings s;
    int q;

    settings_get(&s);
    q = s.utc_offset_q + steps;
    s.utc_offset_q = (int8_t)(q < -56 ? -56 : q > 56 ? 56 : q);    /* UTC-14:00 .. UTC+14:00 */
    settings_set(&s);
}

static void list_update(void)
{
    char t[32], nb[36];
    int pages = (pg.n + ROWS - 1) / ROWS, h = LV_VER_RES - TOP - BAR_H;

    for (int r = 0; r < ROWS; r++) {
        int i = pg.top + r;
        const char *name = "", *value = "";

        if (i < pg.n) {
            if (pg.at == P_TIME) {
                name = "UTC Offset";
                offset_text(t, sizeof t, utc_offset());
                value = t;
            } else if (pg.at == P_FUNC && i == 1) {
                struct settings s;

                settings_get(&s);
                name = "RDS";           /* WFM's station name and text, top line */
                value = s.rds_off ? "OFF" : "ON";
            } else if (pg.at == P_FUNC) {
                name = "REF Adjust";    /* the reference's trim */
                lv_snprintf(t, sizeof t, "%03X", radio_ref);
                value = t;
            } else if (pg.at == P_KEYER) {
                name = key_names[i];
                key_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_AUDIO) {
                name = au_names[i];
                audio_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_DISP) {
                name = disp_names[i];
                disp_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_SCOPE) {
                name = sc_names[i];
                scope_cfg_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_DVSET) {
                name = dv_names[i];
                dv_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_BT) {
                name = bt_names[i];
                bt_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_SDCARD) {
                name = sd_names[i];
                sd_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_MPAD) {
                mpad_row(i, nb, sizeof nb, t, sizeof t);
                name = nb;
                value = t;
            } else if (pg.at == P_MYST) {
                name = my_names[i];
                my_value(t, sizeof t, i);
                value = t;
            } else if (pg.at == P_SET) {
                name = set_groups[i];
            } else {
                name = quick_name(i);
                if (i == Q_SMETER) {
                    struct settings s;
                    settings_get(&s);
                    value = smeter_names[s.smeter_style & 3];
                } else if (i == Q_PAMP) {
                    static const char *const pn[RADIO_PREAMPS] = { "P.AMP1", "P.AMP2", "OFF", "ATT" };
                    value = !radio.rx ? "-" : radio_band_is_vuhf()
                            ? (radio.preamp <= RADIO_PAMP2 ? "ON" : "OFF")
                            : pn[radio.preamp % RADIO_PREAMPS];
                } else if (i == Q_CALL)
                    value = call_ui_show_name(call_ui_show());
            }
        } else if (pg.at == P_QUICK && !pg.n && r == 0) {
            name = "Nothing for this mode yet";
        }
        lv_label_set_text(pg.row_text[r], name);
        lv_obj_set_style_text_color(pg.row_text[r], ui_c(i < pg.n ? UI_FG : UI_DIM), 0);
        lv_label_set_text(pg.row_value[r], value);
        lv_obj_set_style_text_color(pg.row_value[r],
                                    ui_c(IS_EDIT(pg.at) && pg.edit && i == pg.sel ? UI_AMBER : UI_CYAN), 0);
        lv_obj_set_style_bg_opa(pg.row[r], i == pg.sel && i < pg.n ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
    if (pages < 1)
        pages = 1;
    lv_snprintf(t, sizeof t, "%d/%d", pg.top / ROWS + 1, pages);
    lv_label_set_text(pg.page_no, t);
    lv_obj_set_height(pg.thumb, h / pages);
    lv_obj_set_y(pg.thumb, BAR_H + (pg.top / ROWS) * h / pages);
}

/* ------------------------------------------------------------ the outside */

void menu_ui_open(void)
{
    /* the MENU key: open, or the other page */
    want(pg.at == P_MENU1 ? P_MENU2 : P_MENU1);
}

void menu_ui_quick(void)
{
    if (pg.at == P_QUICK) {
        close_all();
    } else {
        pg.sel = pg.top = 0;
        want(P_QUICK);
    }
}

void menu_ui_open_mem(void)
{
    want(P_MEM);
}

void menu_ui_open_scan(void)
{
    want(P_SCAN);
}

void menu_ui_open_mpad(void)
{
    pg.sel = pg.top = 0;
    want(P_MPAD);
}

void menu_ui_open_dvgw(void)
{
    want(P_DVGW);
}

void menu_ui_open_aprs(void)
{
    want(P_APRS);
}

void menu_ui_open_acars(void)
{
    want(P_ACARS);
}

void menu_ui_open_meshcore(void)
{
    want(P_MESHCORE);
}

int menu_ui_is_open(void)
{
    return pg.at != P_NONE;
}

int menu_ui_input(const struct input_event *e)
{
    if (pg.at == P_NONE)
        return 0;
    if (ui_popup_is_open() && (pg.at == P_MYST || pg.at == P_MESHCORE)) {
        if (e->type == INPUT_KEY && e->value && e->id == KEY_EXIT)
            ui_popup_close();
        return 1;
    }
    if (e->type == INPUT_DIAL && e->id == DIAL_MAIN) {
        static int counts;              /* a step a detent (4 counts) */

        counts += e->value;
        if (counts / 4) {
            if (pg.at == P_MENU1 || pg.at == P_MENU2)
                want(counts > 0 ? P_MENU2 : P_MENU1);
            else if (pg.at == P_TIME && pg.edit)
                offset_move(counts / 4);
            else if (pg.at == P_KEYER && pg.edit)
                key_move(pg.sel, counts / 4);
            else if (pg.at == P_AUDIO && pg.edit)
                audio_move(pg.sel, counts / 4);
            else if (pg.at == P_DISP && pg.edit)
                disp_move(pg.sel, counts / 4);
            else if (pg.at == P_SCOPE && pg.edit)
                scope_cfg_move(pg.sel, counts / 4);
            else if (pg.at == P_BT && pg.edit)
                bt_move(pg.sel, counts / 4);
            else if (pg.at == P_MEM || pg.at == P_DVMEM)
                mem_ui_dial(counts / 4);
            else if (pg.at == P_DVGW)
                dvgw_ui_dial(counts / 4);
            else if (pg.at == P_APRS)
                aprs_ui_dial(counts / 4);
            else if (pg.at == P_ACARS)
                acars_ui_dial(counts / 4);
            else if (pg.at == P_MESHCORE)
                meshcore_ui_dial(counts / 4);
            else if (pg.at == P_REF)
                refcal_ui_dial(counts / 4);
            else if (IS_LIST(pg.at))
                list_move(counts / 4);
        }
        counts %= 4;
        return 1;
    }
    if (e->type == INPUT_DIAL) {
        if (pg.at == P_DVGW && e->id == DIAL_AF)
            return 0;                   /* let the physical AF volume knob work live in MMDVM mode */
        return 1;                       /* the other knobs: nothing under a page */
    }
    if (e->type != INPUT_KEY)
        return 0;
    if (!e->value)
        return 1;                       /* acts on the key going down */
    switch (e->id) {
    case KEY_EXIT:
        if (IS_EDIT(pg.at) && pg.edit)
            pg.edit = 0;
        else if (pg.at == P_KEYER || pg.at == P_AUDIO || pg.at == P_MPAD ||
                 pg.at == P_MEM || pg.at == P_SCAN || pg.at == P_METER || pg.at == P_SWR || pg.at == P_SCOPE)
            want(P_MENU1);
        else if (pg.at == P_DVMEM || pg.at == P_GPS)
            want(P_MENU2);
        else if (pg.at == P_DVGW) {
            if (!dvgw_ui_back())
                close_all();
        }
        else if (pg.at == P_MESHCORE) {
            if (!meshcore_ui_back())
                close_all();
        }
        else if (pg.at == P_TIME || pg.at == P_FUNC || pg.at == P_BATT || pg.at == P_MYST ||
                 pg.at == P_DISP || pg.at == P_DVSET || pg.at == P_BT || pg.at == P_SDCARD)
            want(P_SET);
        else if (pg.at == P_REF)
            want(P_FUNC);
        else if (pg.at == P_WLAN) {
            if (!wifi_ui_back())        /* the list or the keyboard first */
                want(P_SET);
        } else if (pg.at == P_SET)
            want(P_MENU1);
        else
            close_all();
        return 1;
    case KEY_MENU:
        if (pg.at == P_QUICK || pg.at == P_SET)
            want(P_MENU1);
        else
            menu_ui_open();
        return 1;
    case KEY_QUICK:
        menu_ui_quick();
        return 1;
    case KEY_MULTI_PUSH:                /* MULTI pushed: the choice opens, as a second touch */
        if (pg.at == P_MEM || pg.at == P_DVMEM)
            mem_ui_push();
        else if (pg.at == P_DVGW)
            dvgw_ui_push();
        else if (IS_LIST(pg.at) && pg.sel < pg.n)
            list_open(pg.sel);
        return 1;
    default:
        return 0;                       /* the others go on to the main screen */
    }
}

void menu_ui_update(int dv)
{
    pg.dv = dv;
    if (note && xTaskGetTickCount() - note_at > pdMS_TO_TICKS(NOTE_MS)) {
        lv_obj_delete(note);
        note = 0;
    }
    if (pg.close || pg.want != P_NONE) {
        if (pg.root)
            lv_obj_delete(pg.root);
        if (pg.at == P_GPS)
            gps_ui_closed();
        if (pg.at == P_REF)
            refcal_ui_closed();
        if (pg.at == P_WLAN)
            wifi_ui_closed();
        if (pg.at == P_BATT)
            battery_ui_closed();
        if (pg.at == P_MEM || pg.at == P_DVMEM)
            mem_ui_closed();
        if (pg.at == P_SCAN)
            scan_ui_closed();
        if (pg.at == P_METER)
            meter_ui_closed();
        if (pg.at == P_SWR)
            swr_ui_closed();
        if (pg.at == P_APRS)
            aprs_ui_closed();
        if (pg.at == P_ACARS)
            acars_ui_closed();
        if (pg.at == P_MESHCORE)
            meshcore_ui_closed();
        if (pg.at == P_DVGW)
            dvgw_ui_closed();
        pg.root = 0;
        pg.at = P_NONE;
        pg.edit = 0;
        if (!pg.close) {
            if (ui_popup_is_open())
                ui_popup_close();
            pg.at = pg.want;
            if (pg.at == P_MENU1 || pg.at == P_MENU2)
                build_menu(pg.at == P_MENU2);
            else if (pg.at == P_GPS)
                build_gps();
            else if (pg.at == P_REF)
                build_ref();
            else if (pg.at == P_WLAN)
                build_wlan();
            else if (pg.at == P_BATT)
                build_batt();
            else if (pg.at == P_MEM || pg.at == P_DVMEM)
                build_mem(pg.at == P_DVMEM);
            else if (pg.at == P_SCAN)
                build_scan();
            else if (pg.at == P_METER)
                build_meter();
            else if (pg.at == P_SWR)
                build_swr();
            else if (pg.at == P_APRS)
                build_aprs();
            else if (pg.at == P_ACARS)
                build_acars();
            else if (pg.at == P_MESHCORE)
                build_meshcore();
            else if (pg.at == P_DVGW)
                build_dvgw();
            else
                build_list(pg.at);
        }
        pg.close = 0;
        pg.want = P_NONE;
    }
    if (IS_LIST(pg.at))
        list_update();
    if (pg.at == P_GPS)
        gps_ui_update();
    if (pg.at == P_REF)
        refcal_ui_update();
    if (pg.at == P_WLAN)
        wifi_ui_update();
    if (pg.at == P_BATT)
        battery_ui_update();
    if (pg.at == P_MEM || pg.at == P_DVMEM)
        mem_ui_update();
    if (pg.at == P_SCAN)
        scan_ui_update();
    if (pg.at == P_METER)
        meter_ui_update();
    if (pg.at == P_SWR)
        swr_ui_update();
    if (pg.at == P_APRS)
        aprs_ui_update();
    if (pg.at == P_ACARS)
        acars_ui_update();
    if (pg.at == P_MESHCORE)
        meshcore_ui_update();
    if (pg.at == P_DVGW)
        dvgw_ui_update();
}
