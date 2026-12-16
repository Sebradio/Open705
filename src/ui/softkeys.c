/* The soft keys: a row of raised tiles (ui_tile_style), each with a name
 * label and a value label (or the name alone); the active key blue; a
 * press lightens the key, a click calls back with its index. A key given a hold (ui_softkeys_hold) calls the hold callback
 * when held, and then not the click one at the release. */
#include "softkeys.h"
#include "popup.h"
#include "theme.h"

struct key {
    lv_obj_t *obj, *name, *value;
    const lv_font_t *alone;             /* the name alone: its font (ui_softkeys_font) */
    bool active, enabled, two;          /* ...; showing a name and a value */
    bool holds, held;                   /* it has a hold; this press was one */
};

struct keys {
    int count;
    bool names_only;                    /* the values not shown: the names alone */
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
    ui_tile_style(k->obj, !k->enabled ? UI_TILE_OFF : k->active ? UI_TILE_CYAN : UI_TILE_NORMAL);
    /* the name white, the value under it dimmer; a name alone white */
    lv_obj_set_style_text_color(k->name, ui_c(k->enabled ? UI_FG : UI_FAINT), 0);
    lv_obj_set_style_text_color(k->value, ui_c(!k->enabled ? UI_FAINT : !k->two ? UI_FG
                                                : k->active ? 0xC8E0FF : 0xA8B2C2), 0);
}

lv_obj_t *ui_softkeys_create(lv_obj_t *parent, int count, ui_softkey_cb cb)
{
    return ui_softkeys_create_right(parent, count, count, cb);
}

lv_obj_t *ui_softkeys_create_right(lv_obj_t *parent, int count, int slots, ui_softkey_cb cb)
{
    int w = LV_HOR_RES / (slots > count ? slots : count), x = LV_HOR_RES - count * w;
    lv_obj_t *o = ui_box(parent, x, UI_SOFTKEYS_Y, LV_HOR_RES - x, UI_SOFTKEYS_HEIGHT);
    struct keys *ks = lv_malloc_zeroed(sizeof *ks);

    ks->count = count > UI_SOFTKEYS_MAX ? UI_SOFTKEYS_MAX : count;
    ks->cb = cb;
    lv_obj_set_user_data(o, ks);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, ks);
    for (int i = 0; i < ks->count; i++) {
        struct key *k = &ks->key[i];

        k->obj = ui_box(o, i * w + 1, 0, w - 2, UI_SOFTKEYS_HEIGHT);
        lv_obj_add_flag(k->obj, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(k->obj, on_click, LV_EVENT_CLICKED, ks);
        lv_obj_add_event_cb(k->obj, on_press, LV_EVENT_PRESSED, ks);
        lv_obj_add_event_cb(k->obj, on_long, LV_EVENT_LONG_PRESSED, ks);
        k->name = ui_text(k->obj, &ui_font_semi_14, UI_FG, "");
        k->value = ui_text(k->obj, &ui_font_bold_16, UI_FG, "");
        k->alone = &ui_font_bold_16;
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
    if (!value || ks->names_only)
        value = "";
    /* with no value the name takes the value's place, centred */
    const char *top = value[0] ? name : "", *big = value[0] ? value : name;

    if (lv_strcmp(lv_label_get_text(k->name), top) || lv_strcmp(lv_label_get_text(k->value), big)) {
        lv_label_set_text(k->name, top);
        lv_label_set_text(k->value, big);
        k->two = value[0] != 0;
        if (k->two) {
            /* two lines of 14 px in 30: the labels' empty rows (over the
             * capitals, under the baseline) outside the key */
            lv_obj_set_style_text_font(k->value, &ui_font_semi_14, 0);
            lv_obj_align(k->name, LV_ALIGN_TOP_MID, 0, -2);
            lv_obj_align(k->value, LV_ALIGN_BOTTOM_MID, 0, 2);
        } else {
            lv_obj_set_style_text_font(k->value, k->alone, 0);
            lv_obj_align(k->value, LV_ALIGN_CENTER, 0, 0);
        }
        restyle(k);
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

    if (i >= 0 && i < ks->count) {
        ks->key[i].alone = font;
        lv_obj_set_style_text_font(ks->key[i].value, font, 0);
    }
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

void ui_softkeys_names_only(lv_obj_t *o)
{
    struct keys *ks = lv_obj_get_user_data(o);

    ks->names_only = true;
}
