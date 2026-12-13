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
#define ROW_H   28
#define KEY_H   34

enum { K_OFF, K_ON, K_RETURN };

static struct {
    lv_obj_t *root;
    int top, h;
    lv_obj_t *k_off, *k_on, *state, *batt, *charge, *dis, *src, *kind;
    unsigned polls;                     /* charger.polls, as shown */
    int on_shown;
    void (*exit)(void);
} b;

static void on_key(lv_event_t *e);

static lv_obj_t *key(lv_obj_t *parent, int x, int y, int kw, int kh, int id, const char *name)
{
    lv_obj_t *k = ui_box(parent, x, y, kw, kh);

    ui_tile_style(k, UI_TILE_NORMAL);
    lv_obj_set_style_bg_color(k, ui_c(0x34445C), LV_STATE_PRESSED);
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
    case K_OFF:
        set_on(0);
        break;
    case K_ON:
        set_on(1);
        break;
    default:
        if (b.exit)
            b.exit();
        break;
    }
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
    b.k_off = key(root, VAL_X, top + 6, 64, 26, K_OFF, "OFF");
    b.k_on = key(root, VAL_X + 68, top + 6, 64, 26, K_ON, "ON");
    b.state = row(1, "State");
    b.batt = row(2, "Battery");
    b.charge = row(3, "Charge");
    b.dis = row(4, "Discharge");
    b.src = row(5, "Source");
    b.kind = row(6, "Source Kind");
    ui_return_icon(key(root, LV_HOR_RES - 10 - UI_POPUP_RETURN_W, ky, UI_POPUP_RETURN_W, KEY_H,
                       K_RETURN, ""));
    b.on_shown = -1;
    b.polls = charger.polls - 1;        /* the first update draws all */
    battery_ui_update();
}

void battery_ui_closed(void)
{
    b.root = 0;
}

void battery_ui_update(void)
{
    /* the source's kind (charger.c: from the USB charger detector) */
    static const char *const kinds[] = {
        "Unknown", "USB port", "1 A charger", "1.5 A charger", "2 A charger", "2.8 A source",
    };
    const struct charger_state *c = &charger;
    const char *state;
    uint32_t colour;
    char t[64], v[16];

    if (!b.root || c->polls == b.polls)
        return;
    b.polls = c->polls;

    if (c->enabled != b.on_shown) {
        b.on_shown = c->enabled;
        ui_tile_style(b.k_off, c->enabled ? UI_TILE_NORMAL : UI_TILE_CYAN);
        ui_tile_style(b.k_on, c->enabled ? UI_TILE_CYAN : UI_TILE_NORMAL);
    }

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

    /* as the status bar shows it (BTVIN), else the charger's ADC */
    volts(v, sizeof v, radio_vd_mv > 0 ? radio_vd_mv : c->vbat_mv);
    lv_label_set_text(b.batt, c->ok || radio_vd_mv > 0 ? v : "-");

    if (c->ok && c->charge_ma)
        format(t, sizeof t, "%d mA  (set %d mA)", c->ichg_ma, c->charge_ma);
    else
        format(t, sizeof t, c->ok ? "%d mA" : "-", c->ichg_ma);
    lv_label_set_text(b.charge, t);
    format(t, sizeof t, c->ok ? "%d mA" : "-", c->idchg_ma);
    lv_label_set_text(b.dis, t);

    if (c->ok && c->source) {
        /* at its limit (the input's voltage or current held down): amber */
        format(t, sizeof t, "%d.%d V  %d mA%s", c->vbus_mv / 1000, c->vbus_mv % 1000 / 100,
               c->iin_ma, c->status & CHARGER_LIMITED ? "  (at its limit)" : "");
        lv_label_set_text(b.src, t);
        lv_obj_set_style_text_color(b.src, ui_c(c->status & CHARGER_LIMITED ? UI_AMBER : UI_FG), 0);
        format(t, sizeof t, "%s (%d mA)", kinds[c->type], c->input_ma);   /* the input limit */
        lv_label_set_text(b.kind, t);
    } else {
        lv_label_set_text(b.src, c->ok ? "none" : "-");
        lv_obj_set_style_text_color(b.src, ui_c(UI_DIM), 0);
        lv_label_set_text(b.kind, "-");
    }
}
