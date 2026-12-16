/* Screens built from a layout file: the JSONC tree walked once, a widget
 * made for each node, and a list kept of the widgets that show a bound
 * value, so ui_layout_update() can give each its value again.
 *
 * A build goes into a new screen and a new list; only when all of it
 * worked does the list replace the old one, so a bad file leaves the
 * screen as it was. */
#include "chip.h"
#include "freq.h"
#include "json.h"
#include "layout.h"
#include "lib.h"
#include "meter.h"
#include "scope.h"
#include "smeter.h"
#include "softkeys.h"
#include "status_bar.h"
#include "theme.h"

#define MAX_NODES  768
#define MAX_BOUND  96
#define MAX_IDS    16
#define MAX_COLOURS 32
#define MAX_STYLES 16

enum kind { K_PANEL, K_LABEL, K_CHIP, K_FREQ, K_SMETER, K_METER, K_STATUS, K_KEY };

struct bound {
    lv_obj_t *obj;
    uint8_t kind, bind, key;            /* key: soft key index */
    char name[12];                      /* soft key: its name */
};

struct list {
    struct bound b[MAX_BOUND];
    int n;
    struct { char id[16]; lv_obj_t *obj; } ids[MAX_IDS];
    int n_ids;
    int key_action[UI_SOFTKEYS_MAX];    /* the soft keys' taps, -1 none */
    int key_hold[UI_SOFTKEYS_MAX];      /* ... and holds */
};

static char text_copy[UI_LAYOUT_MAX_TEXT + 1];
static struct json pool[MAX_NODES];
static struct list lists[2];
static struct list *live = &lists[0], *building;
static const struct ui_layout_app *app;

/* the build in progress: the colour and style tables of the file, the error */
static struct {
    const struct json *colours, *styles;
    char *err;
    int err_size;
    int failed;
    int scopes;
} b;

/* ------------------------------------------------------------ errors */

static int error(const struct json *j, const char *what, const char *name)
{
    if (!b.failed) {
        if (name)
            format(b.err, b.err_size, "line %d: %s \"%s\"", j ? j->line : 0, what, name);
        else
            format(b.err, b.err_size, "line %d: %s", j ? j->line : 0, what);
        b.failed = 1;
    }
    return -1;
}

static int same(const char *a, const char *c)
{
    return lv_strcmp(a, c) == 0;
}

/* ------------------------------------------------------------ values */

static int hexval(const char *s, uint32_t *out)
{
    uint32_t v = 0;
    int n = 0;

    for (; *s; s++, n++) {
        int h = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10
              : *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;

        if (h < 0)
            return 0;
        v = v << 4 | (uint32_t)h;
    }
    *out = v;
    return n == 6;
}

/* "#RRGGBB", a name from the file's "colors", or one of the theme's */
static uint32_t colour(const struct json *j, uint32_t dflt)
{
    static const struct { const char *name; uint32_t c; } theme[] = {
        { "bg0", UI_BG0 }, { "bg1", UI_BG1 }, { "panel", UI_PANEL }, { "panel_hi", UI_PANEL_HI },
        { "key", UI_KEY }, { "key_hi", UI_KEY_HI }, { "edge", UI_EDGE }, { "fg", UI_FG },
        { "dim", UI_DIM }, { "faint", UI_FAINT }, { "cyan", UI_CYAN }, { "amber", UI_AMBER },
        { "green", UI_GREEN }, { "red", UI_RED }, { "violet", UI_VIOLET },
    };
    const char *s = json_str(j, 0);
    uint32_t c;

    if (!j)
        return dflt;
    for (int depth = 0; s && depth < 4; depth++) {          /* names may name names */
        const struct json *named;

        if (s[0] == '#' && hexval(s + 1, &c))
            return c;
        if ((named = json_get(b.colours, s))) {
            s = json_str(named, 0);
            continue;
        }
        for (unsigned i = 0; i < sizeof theme / sizeof theme[0]; i++)
            if (same(s, theme[i].name))
                return theme[i].c;
        break;
    }
    error(j, "unknown colour", s ? s : "?");
    return dflt;
}

static const lv_font_t *font(const struct json *j, const lv_font_t *dflt)
{
    static const struct { const char *name; const lv_font_t *f; } fonts[] = {
        { "semi_12", &ui_font_semi_12 }, { "semi_14", &ui_font_semi_14 },
        { "bold_16", &ui_font_bold_16 }, { "bold_18", &ui_font_bold_18 },
        { "bold_28", &ui_font_bold_28 }, { "freq_36", &ui_font_freq_36 },  /* freq_36: digits and '.' only */
    };
    const char *s = json_str(j, 0);

    if (!j)
        return dflt;
    for (unsigned i = 0; s && i < sizeof fonts / sizeof fonts[0]; i++)
        if (same(s, fonts[i].name))
            return fonts[i].f;
    error(j, "unknown font", s ? s : "?");
    return dflt;
}

static int lookup(const struct json *j, const char *const *names, int n, const char *what)
{
    const char *s = json_str(j, 0);

    if (!j)
        return -1;
    for (int i = 0; s && i < n; i++)
        if (same(s, names[i]))
            return i;
    return error(j, what, s ? s : "?");
}

/* a node's property: its own, else its style's ("style": "panel") */
static const struct json *prop(const struct json *n, const char *key)
{
    const struct json *v = json_get(n, key), *style;

    if (v)
        return v;
    style = json_get(b.styles, json_str(json_get(n, "style"), ""));
    return json_get(style, key);
}

/* ------------------------------------------------------------ building */

static void bind(lv_obj_t *obj, int kind, const struct json *n, int key, const char *name)
{
    struct bound *x;
    int id = lookup(json_get(n, "bind"), app->binds, app->n_binds, "unknown bind");

    if (id < 0)
        return;
    if (building->n >= MAX_BOUND) {
        error(n, "too many bound widgets", 0);
        return;
    }
    x = &building->b[building->n++];
    x->obj = obj, x->kind = kind, x->bind = id, x->key = key;
    lv_strlcpy(x->name, name ? name : "", sizeof x->name);
}

static void on_tap(lv_event_t *e)
{
    int action = (int)(intptr_t)lv_event_get_user_data(e);

    if (app && app->act)
        app->act(action);
}

static void tap(lv_obj_t *obj, const struct json *n)
{
    int action = lookup(json_get(n, "tap"), app->actions, app->n_actions, "unknown tap");

    if (action < 0)
        return;
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(obj, 4);
    lv_obj_add_event_cb(obj, on_tap, LV_EVENT_CLICKED, (void *)(intptr_t)action);
}

static void on_softkey(int i)
{
    int action = live->key_action[i];

    if (action >= 0 && app && app->act)
        app->act(action);
}

static void on_softkey_hold(int i)
{
    int action = live->key_hold[i];

    if (action >= 0 && app && app->act)
        app->act(action);
}

static lv_align_t align_of(const struct json *n)
{
    static const struct { const char *name; lv_align_t a; } aligns[] = {
        { "top_left", LV_ALIGN_TOP_LEFT }, { "top_mid", LV_ALIGN_TOP_MID },
        { "top_right", LV_ALIGN_TOP_RIGHT }, { "left_mid", LV_ALIGN_LEFT_MID },
        { "center", LV_ALIGN_CENTER }, { "right_mid", LV_ALIGN_RIGHT_MID },
        { "bottom_left", LV_ALIGN_BOTTOM_LEFT }, { "bottom_mid", LV_ALIGN_BOTTOM_MID },
        { "bottom_right", LV_ALIGN_BOTTOM_RIGHT },
    };
    const struct json *j = json_get(n, "align");
    const char *s = json_str(j, "top_left");

    for (unsigned i = 0; i < sizeof aligns / sizeof aligns[0]; i++)
        if (same(s, aligns[i].name))
            return aligns[i].a;
    error(j, "unknown align", s);
    return LV_ALIGN_TOP_LEFT;
}

/* x, y (and align) for a widget its own code has already placed */
static void place(lv_obj_t *o, const struct json *n)
{
    lv_obj_align(o, align_of(n), json_int(json_get(n, "x"), 0), json_int(json_get(n, "y"), 0));
}

static void build(lv_obj_t *parent, const struct json *n);

static void children(lv_obj_t *parent, const struct json *list)
{
    if (!list)
        return;
    if (list->type != JSON_ARRAY) {
        error(list, "\"children\" is not a list", 0);
        return;
    }
    for (const struct json *c = list->child; c && !b.failed; c = c->next)
        build(parent, c);
}

static void build_panel(lv_obj_t *parent, const struct json *n)
{
    lv_obj_t *o = ui_box(parent, 0, 0, json_int(json_get(n, "w"), 100), json_int(json_get(n, "h"), 40));
    int clear = lv_strcmp(json_str(prop(n, "bg"), ""), "none") == 0;
    uint32_t fill = clear ? UI_PANEL : colour(prop(n, "bg"), UI_PANEL);

    ui_panel_style(o, json_int(prop(n, "radius"), 0), fill, colour(prop(n, "bg_top"), fill),
                   colour(prop(n, "border"), fill));
    lv_obj_set_style_border_width(o, json_int(prop(n, "border_width"), prop(n, "border") ? 1 : 0), 0);
    if (clear)                          /* "bg": "none": only a holder of its children */
        lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    place(o, n);
    tap(o, n);
    if (json_get(n, "bind"))            /* shown while its value is "enabled" */
        bind(o, K_PANEL, n, 0, 0);
    if (!b.failed && json_get(n, "id") && building->n_ids < MAX_IDS) {
        lv_strlcpy(building->ids[building->n_ids].id, json_str(json_get(n, "id"), ""), 16);
        building->ids[building->n_ids++].obj = o;
    }
    children(o, json_get(n, "children"));
}

static void build_label(lv_obj_t *parent, const struct json *n)
{
    lv_obj_t *o = ui_text(parent, font(prop(n, "font"), &ui_font_semi_14),
                          colour(prop(n, "color"), UI_FG), json_str(json_get(n, "text"), ""));

    if (json_get(n, "w")) {             /* a fixed width: "..." when longer */
        lv_obj_set_width(o, json_int(json_get(n, "w"), 100));
        /* one line high too: with the height left to the text LVGL wraps a
         * long one onto more lines instead of the dots */
        lv_obj_set_height(o, lv_font_get_line_height(lv_obj_get_style_text_font(o, 0)));
        lv_label_set_long_mode(o, LV_LABEL_LONG_DOT);
    }
    place(o, n);
    tap(o, n);
    if (json_get(n, "bind"))
        bind(o, K_LABEL, n, 0, 0);
    if (!b.failed && json_get(n, "id") && building->n_ids < MAX_IDS) {   /* ui_layout_find */
        lv_strlcpy(building->ids[building->n_ids].id, json_str(json_get(n, "id"), ""), 16);
        building->ids[building->n_ids++].obj = o;
    }
}

static void build_chip(lv_obj_t *parent, const struct json *n)
{
    static const char *const looks[] = { "off", "on", "cyan", "green", "outline", "grey", "key",
                                         "key_on" };
    lv_obj_t *o = ui_chip_create(parent, font(prop(n, "font"), &ui_font_semi_12), 0, 0,
                                 json_int(json_get(n, "w"), 0), json_int(json_get(n, "h"), 18),
                                 json_str(json_get(n, "text"), ""));
    int look = json_get(n, "look") ? lookup(json_get(n, "look"), looks, 8, "unknown look") : 1;

    ui_chip_set_look(o, look < 0 ? UI_CHIP_ON : (enum ui_chip_look)look);
    if (prop(n, "radius"))
        lv_obj_set_style_radius(o, json_int(prop(n, "radius"), 4), 0);
    place(o, n);
    tap(o, n);
    if (json_get(n, "bind"))
        bind(o, K_CHIP, n, 0, 0);
    if (json_get(n, "id") && building->n_ids < MAX_IDS) {      /* ui_layout_find */
        lv_strlcpy(building->ids[building->n_ids].id, json_str(json_get(n, "id"), ""), 16);
        building->ids[building->n_ids++].obj = o;
    }
}

static void build_softkeys(lv_obj_t *parent, const struct json *n)
{
    const struct json *keys = json_get(n, "keys");
    int count = json_count(keys), i = 0;
    lv_obj_t *o;

    if (!keys || keys->type != JSON_ARRAY || count < 1 || count > UI_SOFTKEYS_MAX) {
        error(n, "\"keys\": a list of 1 to 8", 0);
        return;
    }
    /* "slots": the keys as wide as that many across, at the right */
    o = ui_softkeys_create_right(parent, count, json_int(json_get(n, "slots"), count), on_softkey);
    if (json_get(n, "values") && !json_int(json_get(n, "values"), 1))
        ui_softkeys_names_only(o);      /* "values": 0, the names alone */
    lv_obj_set_y(o, json_int(json_get(n, "y"), UI_SOFTKEYS_Y));
    for (const struct json *k = keys->child; k; k = k->next, i++) {
        const char *name = json_str(json_get(k, "name"), "");

        ui_softkeys_set(o, i, name, json_str(json_get(k, "text"), ""), false);
        building->key_action[i] = json_get(k, "tap")
            ? lookup(json_get(k, "tap"), app->actions, app->n_actions, "unknown tap") : -1;
        building->key_hold[i] = json_get(k, "hold")
            ? lookup(json_get(k, "hold"), app->actions, app->n_actions, "unknown hold") : -1;
        if (building->key_hold[i] >= 0)
            ui_softkeys_hold(o, i, on_softkey_hold);
        if (json_get(k, "bind"))
            bind(o, K_KEY, k, i, name);
    }
}

static void build(lv_obj_t *parent, const struct json *n)
{
    const char *type = json_str(json_get(n, "type"), 0);
    lv_obj_t *o = 0;

    if (n->type != JSON_OBJECT || !type) {
        error(n, "a widget needs \"type\"", 0);
        return;
    }
    if (same(type, "panel")) {
        build_panel(parent, n);
        return;
    }
    if (same(type, "label")) {
        build_label(parent, n);
        return;
    }
    if (same(type, "chip")) {
        build_chip(parent, n);
        return;
    }
    if (same(type, "softkeys")) {
        build_softkeys(parent, n);
        return;
    }
    if (same(type, "smeter")) {
        o = ui_smeter_create(parent, 0, 0);
        bind(o, K_SMETER, n, 0, 0);
    } else if (same(type, "meter")) {
        o = ui_meter_create(parent, 0, 0);
        if (json_get(n, "w"))
            lv_obj_set_width(o, json_int(json_get(n, "w"), UI_METER_WIDTH));
        if (json_int(json_get(n, "compact"), 0))
            ui_meter_set_compact(o);
        bind(o, K_METER, n, 0, 0);
    } else if (same(type, "freq")) {
        o = ui_freq_create(parent, 0, 0);
        bind(o, K_FREQ, n, 0, 0);
    } else if (same(type, "status_bar")) {
        o = ui_status_bar_create(parent);
        bind(o, K_STATUS, n, 0, 0);
    } else if (same(type, "scope")) {
        if (b.scopes++) {               /* its pixels are static: one there is */
            error(n, "only one scope", 0);
            return;
        }
        o = ui_scope_create(parent, 0);
        /* it places itself: its top and height, and its top enlarged */
        ui_scope_set_geometry(o, json_int(json_get(n, "y"), 0),
                              json_int(json_get(n, "h"), UI_SCOPE_HEIGHT),
                              json_int(json_get(n, "expd_y"), 0));
        if (json_get(n, "id") && building->n_ids < MAX_IDS) {
            lv_strlcpy(building->ids[building->n_ids].id, json_str(json_get(n, "id"), ""), 16);
            building->ids[building->n_ids++].obj = o;
        }
        return;
    } else {
        error(n, "unknown type", type);
        return;
    }
    place(o, n);
    if (json_get(n, "id") && building->n_ids < MAX_IDS) {
        lv_strlcpy(building->ids[building->n_ids].id, json_str(json_get(n, "id"), ""), 16);
        building->ids[building->n_ids++].obj = o;
    }
}

lv_obj_t *ui_layout_build(const char *text, const struct ui_layout_app *a, char *err, int err_size)
{
    struct json_error je;
    const struct json *root, *screen;
    unsigned len = strlen(text);
    lv_obj_t *scr;

    err[0] = 0;
    if (len > UI_LAYOUT_MAX_TEXT) {
        format(err, err_size, "the file is over %d bytes", UI_LAYOUT_MAX_TEXT);
        return 0;
    }
    memcpy(text_copy, text, len + 1);
    if (!(root = json_parse(text_copy, pool, MAX_NODES, &je))) {
        format(err, err_size, "line %d, column %d: %s", je.line, je.column, je.what);
        return 0;
    }
    if (!(screen = json_get(root, "main")) || screen->type != JSON_ARRAY) {
        format(err, err_size, "no \"main\": [ ... ] list of widgets");
        return 0;
    }

    app = a;
    building = live == &lists[0] ? &lists[1] : &lists[0];
    memset(building, 0, sizeof *building);
    for (int i = 0; i < UI_SOFTKEYS_MAX; i++)
        building->key_action[i] = building->key_hold[i] = -1;
    b.colours = json_get(root, "colors");
    b.styles = json_get(root, "styles");
    b.err = err, b.err_size = err_size, b.failed = 0, b.scopes = 0;

    scr = lv_obj_create(0);
    ui_screen_style(scr);
    if (json_get(root, "background")) {
        const struct json *bg = json_get(root, "background");

        lv_obj_set_style_bg_color(scr, ui_c(colour(json_get(bg, "top"), UI_BG1)), 0);
        lv_obj_set_style_bg_grad_color(scr, ui_c(colour(json_get(bg, "bottom"), UI_BG0)), 0);
    }
    children(scr, screen);
    if (b.failed) {
        lv_obj_delete(scr);
        return 0;
    }
    live = building;
    ui_layout_update();
    return scr;
}

/* ------------------------------------------------------------ updating */

void ui_layout_update(void)
{
    for (int i = 0; i < live->n; i++) {
        struct bound *x = &live->b[i];
        struct ui_value v = { "", 0, 0, false, true, 0 };

        app->get(x->bind, &v);
        if (!v.text)
            v.text = "";
        switch (x->kind) {
        case K_PANEL:
            if (v.enabled)
                lv_obj_remove_flag(x->obj, LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(x->obj, LV_OBJ_FLAG_HIDDEN);
            break;
        case K_LABEL:
            if (lv_strcmp(lv_label_get_text(x->obj), v.text))
                lv_label_set_text(x->obj, v.text);
            break;
        case K_CHIP:
            ui_chip_set_text(x->obj, v.text);
            if (v.text[0])
                lv_obj_remove_flag(x->obj, LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(x->obj, LV_OBJ_FLAG_HIDDEN);
            break;
        case K_FREQ:
            ui_freq_set(x->obj, (uint32_t)v.num);
            ui_freq_set_step(x->obj, (uint32_t)v.num2);
            break;
        case K_SMETER:
            ui_smeter_set(x->obj, v.num);
            break;
        case K_METER:
            if (v.ptr)
                ui_meter_set(x->obj, v.ptr);
            break;
        case K_STATUS:
            if (v.ptr)
                ui_status_bar_set(x->obj, v.ptr);
            break;
        case K_KEY:
            ui_softkeys_set(x->obj, x->key, x->name, v.text, v.active);
            ui_softkeys_enable(x->obj, x->key, v.enabled);
            break;
        }
    }
}

lv_obj_t *ui_layout_find(const char *id)
{
    for (int i = 0; i < live->n_ids; i++)
        if (same(live->ids[i].id, id))
            return live->ids[i].obj;
    return 0;
}
