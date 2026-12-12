/* Screens built from a layout file (layout.c): JSONC (JSON with comments
 * and trailing commas, lib/json.c), so a screen can change without
 * building the program again. The format is in src/ui/layout/README.md;
 * the built-in layout is src/ui/layout/main.jsonc.
 *
 * The file says which widgets go where, their look, what each shows (a
 * "bind": a name the app knows, such as "freq") and what a touch does (a
 * "tap": an action name). The widgets themselves are C (the .c files in src/ui); the
 * app supplies the values and the actions (struct ui_layout_app). */
#ifndef UI_LAYOUT_H
#define UI_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#define UI_LAYOUT_MAX_TEXT (32 * 1024)  /* the largest layout file */

/* A bound value, as the app gives it */
struct ui_value {
    const char *text;                   /* labels, chips, soft key values */
    int32_t num;                        /* freq: Hz; smeter: dB to S9; ... */
    int32_t num2;                       /* freq: the tuning step */
    bool active;                        /* soft keys: on (cyan) */
    bool enabled;                       /* soft keys: can be touched */
    const void *ptr;                    /* status_bar: struct ui_status */
};

struct ui_layout_app {
    const char *const *binds;           /* the names a "bind" may use */
    int n_binds;
    const char *const *actions;         /* the names a "tap" may use */
    int n_actions;
    void (*get)(int bind, struct ui_value *v);
    void (*act)(int action);
};

/* Build a screen from @text (not changed; copied). Returns the new screen,
 * not loaded, or 0 with the reason in @err ("line 12: unknown type
 * \"lable\""). On success the old screen's bindings are dropped: the caller
 * loads the new one and deletes the old. */
lv_obj_t *ui_layout_build(const char *text, const struct ui_layout_app *app, char *err, int err_size);
/* Every bound widget gets its value again; only changes redraw */
void ui_layout_update(void);
/* A widget by its "id" in the file, or 0 */
lv_obj_t *ui_layout_find(const char *id);

/* the built-in layout (main.jsonc, linked in by layout_default.S) */
extern const char ui_layout_default[];

#endif
