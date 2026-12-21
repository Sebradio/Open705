/* The MEMORY and DV MEMORY pages (mem_ui.h). */
#include <stdint.h>
#include "lib.h"
#include "mem.h"
#include "mem_ui.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "scan.h"
#include "theme.h"

#define M_ROWS  4
#define ROW_H   36
#define KEY_H   34

enum {
    K_ZONE = 1, K_SCAN, K_UP, K_DOWN, K_ADD, K_RECALL, K_SKIP, K_DEL, K_RETURN,
};

static struct {
    lv_obj_t *root;
    int top, h, dv_only;
    int zone;                           /* -1 = All, 0..n_zones-1 */
    int sel, scroll;                    /* index in filtered list */
    int map[MEM_MAX_CHANS];             /* filtered row -> channel index */
    int count;
    uint32_t seq_shown;
    int scan_shown;
    lv_obj_t *zone_lbl, *scan_btn, *scan_lbl;
    lv_obj_t *row[M_ROWS], *r_num[M_ROWS], *r_name[M_ROWS], *r_freq[M_ROWS], *r_tag[M_ROWS];
    lv_obj_t *empty_lbl;
    void (*exit)(void);
    void (*close_all)(void);
} m;

static void rebuild_filter(void)
{
    int total = mem_count();
    struct mem_chan c;

    if (m.zone >= mem_zone_count())
        m.zone = -1;
    m.count = 0;
    for (int i = 0; i < total; i++) {
        if (!mem_get(i, &c))
            continue;
        if (m.zone >= 0 && (int)c.zone != m.zone)
            continue;
        if (m.dv_only && !RADIO_MODE_DV(c.mode))
            continue;
        m.map[m.count++] = i;
    }
    if (m.sel >= m.count)
        m.sel = m.count > 0 ? m.count - 1 : 0;
    if (m.sel < 0)
        m.sel = 0;
    if (m.scroll > m.sel)
        m.scroll = m.sel;
    if (m.sel >= m.scroll + M_ROWS)
        m.scroll = m.sel - M_ROWS + 1;
    if (m.scroll < 0)
        m.scroll = 0;
}

static void refresh(void)
{
    char t[48], zn[MEM_NAME_LEN];
    struct mem_chan c;

    if (!m.root)
        return;
    rebuild_filter();

    if (m.zone < 0)
        lv_snprintf(t, sizeof t, "Zone: Toutes (%d)", m.count);
    else {
        mem_zone_get(m.zone, zn, sizeof zn);
        lv_snprintf(t, sizeof t, "Z%d: %s (%d)", m.zone + 1, zn, m.count);
    }
    lv_label_set_text(m.zone_lbl, t);

    int scanning = scan.kind == SCAN_MEM;
    lv_label_set_text(m.scan_lbl, scanning ? "STOP" : "SCAN");
    ui_tile_style(m.scan_btn, scanning ? UI_TILE_CYAN : UI_TILE_NORMAL);

    if (m.count == 0) {
        lv_obj_remove_flag(m.empty_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(m.empty_lbl, m.dv_only
            ? "Aucune memoire DV/TETRA\nUtilisez +MW ou l'editeur Web USB"
            : "Aucune memoire dans cette zone\nAppuyez sur +MW ou editeur Web USB");
    } else {
        lv_obj_add_flag(m.empty_lbl, LV_OBJ_FLAG_HIDDEN);
    }

    int act = mem_active();
    for (int r = 0; r < M_ROWS; r++) {
        int fi = m.scroll + r;

        if (fi < m.count && mem_get(m.map[fi], &c)) {
            int idx = m.map[fi];
            int is_sel = fi == m.sel;
            int is_act = idx == act;

            lv_obj_remove_flag(m.row[r], LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_opa(m.row[r], is_sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            lv_snprintf(t, sizeof t, "%03d", idx + 1);
            lv_label_set_text(m.r_num[r], t);
            lv_obj_set_style_text_color(m.r_num[r], ui_c(is_act ? UI_AMBER : UI_DIM), 0);

            lv_label_set_text(m.r_name[r], c.name[0] ? c.name : "(sans nom)");
            lv_obj_set_style_text_color(m.r_name[r], ui_c(c.flags & MEM_F_SKIP ? UI_DIM : UI_FG), 0);

            lv_snprintf(t, sizeof t, "%lu.%03lu.%02lu",
                        (unsigned long)(c.rx_hz / 1000000u),
                        (unsigned long)(c.rx_hz / 1000u % 1000u),
                        (unsigned long)(c.rx_hz % 1000u / 10u));
            lv_label_set_text(m.r_freq[r], t);

            if (c.mode == RADIO_DMR && c.dmr_bp_key)
                lv_snprintf(t, sizeof t, "DMR%s BP%u%s",
                            c.dup == MEM_DUP_MINUS ? "-" : c.dup == MEM_DUP_PLUS ? "+" : "",
                            (unsigned)c.dmr_bp_key, (c.flags & MEM_F_SKIP) ? " S" : "");
            else
                lv_snprintf(t, sizeof t, "%s%s%s", mem_mode_name(c.mode),
                            c.dup == MEM_DUP_MINUS ? " -" : c.dup == MEM_DUP_PLUS ? " +" : "",
                            (c.flags & MEM_F_SKIP) ? " SKP" : "");
            lv_label_set_text(m.r_tag[r], t);
            lv_obj_set_style_text_color(m.r_tag[r], ui_c((c.flags & MEM_F_SKIP) ? UI_AMBER
                : (c.mode == RADIO_DMR && c.dmr_bp_key) ? UI_AMBER : UI_CYAN), 0);
        } else {
            lv_obj_add_flag(m.row[r], LV_OBJ_FLAG_HIDDEN);
        }
    }
    m.seq_shown = mem_seq();
    m.scan_shown = scan.kind;
}

static void recall_selected(void)
{
    if (m.count <= 0 || m.sel < 0 || m.sel >= m.count)
        return;
    scan_stop();
    if (mem_apply(m.map[m.sel]) == 0) {
        if (m.close_all)
            m.close_all();
    } else {
        menu_ui_note_in("Frequence/mode hors plage", UI_AMBER);
    }
}

static void on_row(lv_event_t *e)
{
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    int fi = m.scroll + r;

    if (fi >= m.count)
        return;
    if (fi == m.sel)
        recall_selected();
    else {
        m.sel = fi;
        refresh();
    }
}

static void on_key(lv_event_t *e)
{
    char t[40];

    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_ZONE:
        m.zone++;
        if (m.zone >= mem_zone_count())
            m.zone = -1;
        m.sel = m.scroll = 0;
        refresh();
        break;
    case K_SCAN:
        if (scan.kind == SCAN_MEM) {
            scan_stop();
            menu_ui_note("Scan arrete");
        } else if (scan_start_mem(m.zone, m.dv_only) == 0) {
            menu_ui_note("Scan memoires demarre");
        } else {
            menu_ui_note_in("Aucun canal a scanner", UI_AMBER);
        }
        refresh();
        break;
    case K_UP:
        mem_ui_dial(-1);
        break;
    case K_DOWN:
        mem_ui_dial(1);
        break;
    case K_ADD: {
        int z = m.zone >= 0 ? m.zone : 0;
        int idx = mem_add_current(z);

        if (idx >= 0) {
            lv_snprintf(t, sizeof t, "Memoire #%d ajoutee", idx + 1);
            menu_ui_note(t);
            refresh();
        } else {
            menu_ui_note_in("Memoire pleine (250)", UI_RED);
        }
        break;
    }
    case K_RECALL:
        recall_selected();
        break;
    case K_SKIP:
        if (m.count > 0 && m.sel < m.count) {
            int sk = mem_toggle_skip(m.map[m.sel]);

            menu_ui_note(sk ? "Canal ignore au scan (SKIP)" : "Canal inclus au scan");
            refresh();
        }
        break;
    case K_DEL:
        if (m.count > 0 && m.sel < m.count) {
            mem_delete(m.map[m.sel]);
            menu_ui_note("Memoire supprimee");
            refresh();
        }
        break;
    default:
        if (m.exit)
            m.exit();
        break;
    }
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

void mem_ui_build(lv_obj_t *root, int top, int dv_only, void (*exit)(void), void (*close_all)(void))
{
    int ky, ly, lw = 408;

    lv_obj_update_layout(root);
    m.root = root;
    m.top = top;
    m.h = lv_obj_get_height(root);
    m.dv_only = dv_only;
    m.exit = exit;
    m.close_all = close_all;
    m.zone = -1;
    m.sel = m.scroll = 0;

    /* Zone bar + quick SCAN button */
    btn(root, 6, top + 4, 326, 28, K_ZONE, "Zone: Toutes", &m.zone_lbl);
    m.scan_btn = btn(root, 338, top + 4, 136, 28, K_SCAN, "SCAN", &m.scan_lbl);

    /* 4-row channel list */
    ly = top + 36;
    for (int r = 0; r < M_ROWS; r++) {
        lv_obj_t *b = ui_box(root, 4, ly + r * ROW_H, lw, ROW_H);

        lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_border_color(b, ui_c(UI_EDGE), 0);
        lv_obj_set_style_bg_color(b, ui_c(0x0E6A80), 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)r);
        m.row[r] = b;

        m.r_num[r] = ui_text(b, &ui_font_semi_14, UI_DIM, "");
        lv_obj_set_pos(m.r_num[r], 4, 9);

        m.r_name[r] = ui_text(b, &ui_font_bold_16, UI_FG, "");
        lv_obj_set_pos(m.r_name[r], 38, 8);
        lv_obj_set_width(m.r_name[r], 160);
        lv_label_set_long_mode(m.r_name[r], LV_LABEL_LONG_CLIP);

        m.r_freq[r] = ui_text(b, &ui_font_bold_16, UI_FG, "");
        lv_obj_set_pos(m.r_freq[r], 202, 8);

        m.r_tag[r] = ui_text(b, &ui_font_semi_14, UI_CYAN, "");
        lv_obj_align(m.r_tag[r], LV_ALIGN_RIGHT_MID, -6, 0);
    }

    m.empty_lbl = ui_text(root, &ui_font_semi_14, UI_DIM, "");
    lv_obj_set_pos(m.empty_lbl, 24, ly + 44);

    /* Right Up / Down keys */
    btn(root, 418, ly, 56, 68, K_UP, "\xE2\x96\xB2", 0);
    btn(root, 418, ly + 74, 56, 68, K_DOWN, "\xE2\x96\xBC", 0);

    /* Bottom action bar: 4 buttons (88 px each, 6 px gap) + Return at x=382 */
    ky = m.h - KEY_H - 4;
    btn(root, 6, ky, 88, KEY_H, K_ADD, "+MW", 0);
    btn(root, 100, ky, 88, KEY_H, K_RECALL, "RAPPEL", 0);
    btn(root, 194, ky, 88, KEY_H, K_SKIP, "SKIP", 0);
    btn(root, 288, ky, 88, KEY_H, K_DEL, "SUPPR", 0);
    ui_return_icon(btn(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky, UI_POPUP_RETURN_W, KEY_H,
                       K_RETURN, "", 0));

    refresh();
}

void mem_ui_closed(void)
{
    m.root = 0;
}

void mem_ui_update(void)
{
    if (!m.root)
        return;
    if (mem_seq() != m.seq_shown || (int)scan.kind != m.scan_shown)
        refresh();
}

void mem_ui_dial(int steps)
{
    if (!m.root || m.count <= 0)
        return;
    m.sel += steps;
    if (m.sel < 0)
        m.sel = 0;
    if (m.sel >= m.count)
        m.sel = m.count - 1;
    if (m.sel < m.scroll)
        m.scroll = m.sel;
    if (m.sel >= m.scroll + M_ROWS)
        m.scroll = m.sel - M_ROWS + 1;
    refresh();
}

void mem_ui_push(void)
{
    recall_selected();
}
