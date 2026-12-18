/* The BATTERY page (battery_ui.h). It reads struct charger, which
 * charger_poll() fills once a second in this same task (main.c). */
#include <stdint.h>

#include "charger.h"
#include "lib.h"
#include "menu_ui.h"
#include "popup.h"
#include "radio.h"
#include "settings.h"
#include "theme.h"
#include "battery_ui.h"

#define LBL_X   14
#define VAL_X   180                     /* "Charging (Power ON)" is long */
#define ROW_H   26
#define KEY_H   34

enum { K_CHARGE, K_RETURN };

/* a switch: its two choices' names either side, the right one when on */
struct sw {
    lv_obj_t *track, *knob, *left, *right;
};

static struct {
    lv_obj_t *root;
    int top, h;
    struct sw charge;                   /* Charging (Power ON): OFF ON */
    lv_obj_t *display;                  /* Battery Display: a choice, Percent or Bars */
    lv_obj_t *power, *state, *batt, *current, *src, *kind;
    unsigned polls;                     /* charger.polls, as shown */
    int on_shown, bars_shown;
    void (*exit)(void);
} b;

static void on_key(lv_event_t *e);

static lv_obj_t *key(lv_obj_t *parent, int x, int y, int kw, int kh, int id, const char *name)
{
    lv_obj_t *k = ui_box(parent, x, y, kw, kh);

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(k, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    if (*name)
        lv_obj_center(ui_text(k, &ui_font_bold_16, UI_FG, name));
    return k;
}

/* a row's dim label, and the label for its value */
static lv_obj_t *row(int i, const char *name)
{
    int y = b.top + 8 + i * ROW_H;
    lv_obj_t *l = ui_text(b.root, &ui_font_semi_14, UI_DIM, name);

    lv_obj_set_pos(l, LBL_X, y + 4);
    l = ui_text(b.root, &ui_font_bold_16, UI_FG, "");
    lv_obj_set_pos(l, VAL_X, y + 3);
    return l;
}

#define SW_W 46
#define SW_H 24

/* row @i's switch, a touch on it: @id to on_key */
static void switch_make(struct sw *w, int i, int id, const char *left, const char *right)
{
    int y = b.top + 6 + i * ROW_H, lw;

    w->left = ui_text(b.root, &ui_font_bold_16, UI_DIM, left);
    lv_obj_set_pos(w->left, VAL_X, y + 2);
    lw = 36;                            /* the same for every switch: their tracks in line */
    w->track = ui_box(b.root, VAL_X + lw + 8, y, SW_W, SW_H);
    lv_obj_set_style_radius(w->track, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(w->track, LV_OPA_COVER, 0);
    lv_obj_add_flag(w->track, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(w->track, 12);
    lv_obj_add_event_cb(w->track, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    w->knob = ui_box(w->track, 2, 2, SW_H - 4, SW_H - 4);
    lv_obj_set_style_radius(w->knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(w->knob, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(w->knob, ui_c(UI_FG), 0);
    lv_obj_remove_flag(w->knob, LV_OBJ_FLAG_CLICKABLE);
    w->right = ui_text(b.root, &ui_font_bold_16, UI_DIM, right);
    lv_obj_set_pos(w->right, VAL_X + lw + 8 + SW_W + 8, y + 2);
}

/* on: the knob right, the track cyan, the right name lit */
static void switch_show(struct sw *w, int on)
{
    lv_obj_set_style_bg_color(w->track, ui_c(on ? UI_CYAN : UI_FAINT), 0);
    lv_obj_set_x(w->knob, on ? SW_W - SW_H + 2 : 2);
    lv_obj_set_style_text_color(w->left, ui_c(on ? UI_DIM : UI_FG), 0);
    lv_obj_set_style_text_color(w->right, ui_c(on ? UI_FG : UI_DIM), 0);
}

static void set_bars(int bars)
{
    struct settings s;

    settings_get(&s);
    s.batt_bars = (uint8_t)bars;
    settings_set(&s);
    b.polls--;
}

/* the switch, into the settings; the charger follows at its next poll */
static void set_on(int on)
{
    struct settings s;

    settings_get(&s);
    s.charge_off = !on;
    settings_set(&s);
    charger.enabled = on;
    b.polls--;                          /* shown again at once */
}

static void on_key(lv_event_t *e)
{
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case K_CHARGE:
        set_on(!charger.enabled);
        break;
    default:
        if (b.exit)
            b.exit();
        break;
    }
}

static void on_display(lv_event_t *e)
{
    set_bars(lv_dropdown_get_selected(lv_event_get_target(e)) == 1);
}

/* Battery Display: a drop-down (a choice of styles, not on or off), in
 * the theme's colours */
static lv_obj_t *display_make(int i)
{
    lv_obj_t *d = lv_dropdown_create(b.root), *list;

    lv_dropdown_set_options_static(d, "Percent\nBars");
    lv_dropdown_set_symbol(d, "\xE2\x96\xBC");      /* our fonts have no LVGL symbols */
    lv_obj_set_pos(d, VAL_X, b.top + 4 + i * ROW_H);
    lv_obj_set_size(d, 130, 26);
    lv_obj_set_style_pad_ver(d, 2, 0);
    lv_obj_set_style_pad_hor(d, 8, 0);
    lv_obj_set_style_radius(d, 4, 0);
    lv_obj_set_style_bg_color(d, ui_c(UI_PANEL_HI), 0);
    lv_obj_set_style_border_color(d, ui_c(UI_EDGE), 0);
    lv_obj_set_style_border_width(d, 1, 0);
    lv_obj_set_style_text_color(d, ui_c(UI_FG), 0);
    lv_obj_set_style_text_font(d, &ui_font_bold_16, 0);
    lv_obj_set_ext_click_area(d, 6);
    lv_obj_add_event_cb(d, on_display, LV_EVENT_VALUE_CHANGED, 0);
    list = lv_dropdown_get_list(d);
    lv_obj_set_style_bg_color(list, ui_c(UI_PANEL_HI), 0);
    lv_obj_set_style_border_color(list, ui_c(UI_CYAN), 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_radius(list, 4, 0);
    lv_obj_set_style_text_color(list, ui_c(UI_FG), 0);
    lv_obj_set_style_text_font(list, &ui_font_bold_16, 0);
    lv_obj_set_style_bg_color(list, ui_c(0x0E6A80), LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(list, ui_c(0x0E6A80), LV_PART_SELECTED | LV_STATE_PRESSED);
    return d;
}

/* mV as "6.91 V" */
static void volts(char *t, int size, int mv)
{
    format(t, size, "%d.%02d V", mv / 1000, mv % 1000 / 10);
}

void battery_ui_build(lv_obj_t *root, int top, void (*exit)(void))
{
    int ky;

    lv_obj_update_layout(root);
    b.h = lv_obj_get_height(root);
    b.root = root;
    b.top = top;
    b.exit = exit;
    ky = b.h - KEY_H - 4;

    row(0, "Charging (Power ON)");
    switch_make(&b.charge, 0, K_CHARGE, "OFF", "ON");
    row(1, "Battery Display");
    b.display = display_make(1);
    b.power = row(2, "Power Source");
    b.batt = row(3, "Battery");
    b.state = row(4, "State");
    b.current = row(5, "Current");
    b.src = row(6, "Input");
    b.kind = row(7, "USB Port");
    ui_return_icon(key(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky, UI_POPUP_RETURN_W, KEY_H,
                       K_RETURN, ""));
    b.on_shown = b.bars_shown = -1;
    b.polls = charger.polls - 1;        /* the first update draws all */
    battery_ui_update();
}

void battery_ui_closed(void)
{
    b.root = 0;
}

void battery_ui_update(void)
{
    /* the USB port's, the detector's register 3 bits 3..0 (MAX14656's
     * charger type, BC1.2 and Apple's; stock's input limits for them,
     * charger.c DETECT, agree: 500, 1500, 1500, 500, 1000, 2000 mA) */
    static const char *const usb_kinds[16] = {
        "nothing", "PC port", "PC port, charging", "USB charger", "Apple", "Apple", "Apple", "special",
        "-", "-", "-", "-", "Apple", "-", "-", "-",
    };
    const struct charger_state *c = &charger;
    const char *state;
    uint32_t colour;
    char t[64], v[16];
    struct settings s;
    int pw = charger_power(), pct = charger_percent();

    if (!b.root || c->polls == b.polls)
        return;
    b.polls = c->polls;

    if (c->enabled != b.on_shown) {
        b.on_shown = c->enabled;
        switch_show(&b.charge, c->enabled);
    }
    settings_get(&s);
    if (s.batt_bars != b.bars_shown) {
        b.bars_shown = s.batt_bars;
        lv_dropdown_set_selected(b.display, s.batt_bars ? 1 : 0);
    }

    /* DC or USB from the input's voltage (charger.h CHARGER_DC_MV) */
    if (!c->ok)
        format(t, sizeof t, "-");
    else if (pw == CHARGER_ON_DC)
        format(t, sizeof t, "DC  %d.%d V", c->vbus_mv / 1000, c->vbus_mv % 1000 / 100);
    else if (pw == CHARGER_ON_USB)
        format(t, sizeof t, "USB  %d.%d V", c->vbus_mv / 1000, c->vbus_mv % 1000 / 100);
    else
        format(t, sizeof t, "Battery");
    lv_label_set_text(b.power, t);
    lv_obj_set_style_text_color(b.power, ui_c(pw == CHARGER_ON_BATTERY ? UI_FG : UI_CYAN), 0);

    if (!c->ok)
        state = "The charger does not answer", colour = UI_RED;
    else if (!c->source)
        state = "On battery: no source", colour = UI_DIM;
    else if (!c->enabled)
        state = "Not charging: OFF", colour = UI_DIM;
    else if (c->status & CHARGER_FAST)
        state = "Charging (fast)", colour = UI_GREEN;
    else if (c->status & CHARGER_PRE)
        state = "Charging (pre-charge)", colour = UI_GREEN;
    else
        state = "Not charging: full, or waiting", colour = UI_AMBER;
    lv_label_set_text(b.state, state);
    lv_obj_set_style_text_color(b.state, ui_c(colour), 0);

    /* the charger's ADC (BTVIN, AN7, read 4.9 V against its 6.4 V: not
     * the battery's) and the charge it makes */
    volts(v, sizeof v, c->vbat_mv);
    if (!c->ok)
        format(t, sizeof t, "-");
    else if (charger_no_battery())
        format(t, sizeof t, "none");
    else if (pct >= 0)
        format(t, sizeof t, "%d %%   %s", pct, v);
    else
        format(t, sizeof t, "%s", v);
    lv_label_set_text(b.batt, t);
    lv_obj_set_style_text_color(b.batt, ui_c(pct < 0 ? UI_FG : pct <= 5 ? UI_RED : pct <= 15 ? UI_AMBER
                                                                     : UI_GREEN), 0);

    if (!c->ok)
        format(t, sizeof t, "-");
    else if (c->ichg_ma)
        format(t, sizeof t, "%d mA in  (set %d mA)", c->ichg_ma, c->charge_ma);
    else if (c->idchg_ma)
        format(t, sizeof t, "%d mA out", c->idchg_ma);
    else
        format(t, sizeof t, "0 mA");
    lv_label_set_text(b.current, t);

    if (c->ok && c->source) {
        /* at its limit (the input's voltage or current held down): amber */
        format(t, sizeof t, "%d.%d V  %d mA%s", c->vbus_mv / 1000, c->vbus_mv % 1000 / 100,
               c->iin_ma, c->status & CHARGER_LIMITED ? "  (at its limit)" : "");
        lv_label_set_text(b.src, t);
        lv_obj_set_style_text_color(b.src, ui_c(c->status & CHARGER_LIMITED ? UI_AMBER : UI_FG), 0);
    } else {
        lv_label_set_text(b.src, c->ok ? "none" : "-");
        lv_obj_set_style_text_color(b.src, ui_c(UI_DIM), 0);
    }
    /* the USB charger detector's (MAX14656: D+ D-, BC1.2): what is on the
     * USB port, whatever else powers the radio */
    if (c->ok && c->usb_code >= 0 && (c->usb_code & 15)) {
        format(t, sizeof t, "%s (%d.%d A)", usb_kinds[c->usb_code & 15], c->input_ma / 1000,
               c->input_ma % 1000 / 100);
        lv_label_set_text(b.kind, t);
    } else {
        lv_label_set_text(b.kind, c->ok && c->source ? "nothing" : "-");
    }
}
