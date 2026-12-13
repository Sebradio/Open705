/* The soft keys: a row of panels, each with a name label, a value label and
 * an underline; a press lightens the key, a click calls back with its
 * index. A key given a hold (ui_softkeys_hold) calls the hold callback
 * when held, and then not the click one at the release. */
#include "softkeys.h"
#include "popup.h"
#include "theme.h"

struct key {
    lv_obj_t *obj, *name, *value, *bar;
    bool active, enabled;
    bool holds, held;                   /* it has a hold; this press was one */
};

struct keys {
    int count;
    ui_softkey_cb cb, hold_cb;
    struct key key[UI_SOFTKEYS_MAX];
};

static void on_delete(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

static void on_click(lv_event_t *e)
{
    struct keys *k = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target(e);

    for (int i = 0; i < k->count; i++)
        if (k->key[i].obj == t && k->key[i].enabled && !k->key[i].held && k->cb)
            k->cb(i);
}

static void on_press(lv_event_t *e)
{
    struct keys *k = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target(e);

    for (int i = 0; i < k->count; i++)
        if (k->key[i].obj == t)
            k->key[i].held = false;
}

static void on_long(lv_event_t *e)
{
    struct keys *k = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_target(e);

    for (int i = 0; i < k->count; i++)
        if (k->key[i].obj == t && k->key[i].holds && k->key[i].enabled && k->hold_cb) {
            k->key[i].held = true;
            k->hold_cb(i);
        }
}

static void restyle(struct key *k)
{
    uint32_t edge = k->active ? UI_CYAN : 0x283444;

    lv_obj_set_style_border_color(k->obj, ui_c(edge), 0);
    lv_obj_set_style_text_color(k->value, ui_c(!k->enabled ? UI_FAINT : k->active ? UI_CYAN : UI_FG), 0);
    lv_obj_set_style_text_color(k->name, ui_c(k->enabled ? UI_DIM : UI_FAINT), 0);
    if (k->active)
        lv_obj_remove_flag(k->bar, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(k->bar, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *ui_softkeys_create(lv_obj_t *parent, int count, ui_softkey_cb cb)
{
    lv_obj_t *o = ui_box(parent, 0, UI_SOFTKEYS_Y, LV_HOR_RES, UI_SOFTKEYS_HEIGHT);
    struct keys *ks = lv_malloc_zeroed(sizeof *ks);
    int w = LV_HOR_RES / count;

    ks->count = count > UI_SOFTKEYS_MAX ? UI_SOFTKEYS_MAX : count;
    ks->cb = cb;
    lv_obj_set_user_data(o, ks);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, ks);
    for (int i = 0; i < ks->count; i++) {
        struct key *k = &ks->key[i];

        k->obj = ui_box(o, i * w + 2, 0, w - 4, UI_SOFTKEYS_HEIGHT);
        ui_panel_style(k->obj, 6, UI_KEY, UI_KEY_HI, 0x283444);
        lv_obj_add_flag(k->obj, LV_OBJ_FLAG_CLICKABLE);
        /* pressed: lighter */
        lv_obj_set_style_bg_color(k->obj, ui_c(0x34445C), LV_STATE_PRESSED);
        lv_obj_set_style_bg_grad_color(k->obj, ui_c(0x222E40), LV_STATE_PRESSED);
        lv_obj_add_event_cb(k->obj, on_click, LV_EVENT_CLICKED, ks);
        lv_obj_add_event_cb(k->obj, on_press, LV_EVENT_PRESSED, ks);
        lv_obj_add_event_cb(k->obj, on_long, LV_EVENT_LONG_PRESSED, ks);
        k->name = ui_text(k->obj, &ui_font_semi_12, UI_DIM, "");
        k->value = ui_text(k->obj, &ui_font_bold_16, UI_FG, "");
        k->bar = ui_box(k->obj, 0, 0, 20, 2);
        lv_obj_set_style_bg_opa(k->bar, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(k->bar, ui_c(UI_CYAN), 0);
        lv_obj_set_style_radius(k->bar, 1, 0);
        lv_obj_align(k->bar, LV_ALIGN_BOTTOM_MID, 0, -1);
        k->enabled = true;
        restyle(k);
    }
    return o;
}

void ui_softkeys_set(lv_obj_t *o, int i, const char *name, const char *value, bool active)
{
    struct keys *ks = lv_obj_get_user_data(o);
    struct key *k;

    if (i < 0 || i >= ks->count)
        return;
    k = &ks->key[i];
    if (!value)
        value = "";
    /* with no value the name takes the value's place, centred */
    const char *top = value[0] ? name : "", *big = value[0] ? value : name;

    if (lv_strcmp(lv_label_get_text(k->name), top) || lv_strcmp(lv_label_get_text(k->value), big)) {
        lv_label_set_text(k->name, top);
        lv_label_set_text(k->value, big);
        if (value[0]) {
            lv_obj_align(k->name, LV_ALIGN_TOP_MID, 0, 2);
            lv_obj_align(k->value, LV_ALIGN_BOTTOM_MID, 0, -3);
        } else {
            lv_obj_align(k->value, LV_ALIGN_CENTER, 0, 0);
        }
    }
    if (active != k->active) {
        k->active = active;
        restyle(k);
    }
}

void ui_softkeys_enable(lv_obj_t *o, int i, bool enabled)
{
    struct keys *ks = lv_obj_get_user_data(o);

    if (i >= 0 && i < ks->count && ks->key[i].enabled != enabled) {
        ks->key[i].enabled = enabled;
        restyle(&ks->key[i]);
    }
}

void ui_softkeys_font(lv_obj_t *o, int i, const lv_font_t *font)
{
    struct keys *ks = lv_obj_get_user_data(o);

    if (i >= 0 && i < ks->count)
        lv_obj_set_style_text_font(ks->key[i].value, font, 0);
}

void ui_softkeys_return(lv_obj_t *o, int i)
{
    struct keys *ks = lv_obj_get_user_data(o);

    if (i < 0 || i >= ks->count)
        return;
    ui_softkeys_set(o, i, "", 0, false);
    ui_return_icon(ks->key[i].obj);
}

void ui_softkeys_hold(lv_obj_t *o, int i, ui_softkey_cb cb)
{
    struct keys *ks = lv_obj_get_user_data(o);

    if (i < 0 || i >= ks->count)
        return;
    ks->hold_cb = cb;
    ks->key[i].holds = true;
}
