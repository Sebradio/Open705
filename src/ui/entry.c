/* The entry popup (entry.h): keys in the tiles' style, the text so far at
 * the top right, amber, with a '_' where the next character goes. */
#include "entry.h"
#include "popup.h"
#include "theme.h"

#define X 6
#define Y 26
#define W 468
#define H 244
#define KW 40                           /* a key */
#define KH 34
#define GX 45                           /* key to key */
#define GY 40
#define TOP 36                          /* the first row */
#define LEFT 12                         /* the first column: ten keys, about centred */
_Static_assert(LEFT + 9 * GX + KW <= W - 10, "the keys inside the card");

static char text[UI_ENTRY_MAX + 1];
static int len, max_len;
static void (*done_cb)(const char *);
static lv_obj_t *field;

static void show(void)
{
    char b[UI_ENTRY_MAX + 2];
    int i;

    for (i = 0; i < len; i++)
        b[i] = text[i];
    if (len < max_len)
        b[i++] = '_';
    b[i] = 0;
    lv_label_set_text(field, b);
}

static void closed(void)
{
    done_cb = 0;
}

static void on_key(lv_event_t *e)
{
    int k = (int)(intptr_t)lv_event_get_user_data(e);

    if (k == '\n') {                    /* ENT: the text, and closed */
        void (*cb)(const char *) = done_cb;

        text[len] = 0;
        ui_popup_close();               /* done_cb cleared by closed() */
        if (cb)
            cb(text);
        return;
    }
    if (k == '\b') {
        if (len)
            len--;
    } else if (len < max_len) {
        text[len++] = (char)k;
    }
    show();
}

/* French AZERTY keymaps for LVGL lv_keyboard (TEXT_LOWER & TEXT_UPPER) */
static const char *const azerty_lc_map[] = {
    "1#", "a", "z", "e", "r", "t", "y", "u", "i", "o", "p", LV_SYMBOL_BACKSPACE, "\n",
    "ABC", "q", "s", "d", "f", "g", "h", "j", "k", "l", "m", LV_SYMBOL_NEW_LINE, "\n",
    "#", "-", "w", "x", "c", "v", "b", "n", ".", ",", ":", "?", "\n",
    LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};

static const lv_buttonmatrix_ctrl_t azerty_lc_ctrl[] = {
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, LV_BUTTONMATRIX_CTRL_CHECKED | 7,
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 6, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, LV_BUTTONMATRIX_CTRL_CHECKED | 6,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 2, LV_BUTTONMATRIX_CTRL_CHECKED | 2, 6, LV_BUTTONMATRIX_CTRL_CHECKED | 2, LV_KEYBOARD_CTRL_BUTTON_FLAGS | 2
};

static const char *const azerty_uc_map[] = {
    "1#", "A", "Z", "E", "R", "T", "Y", "U", "I", "O", "P", LV_SYMBOL_BACKSPACE, "\n",
    "abc", "Q", "S", "D", "F", "G", "H", "J", "K", "L", "M", LV_SYMBOL_NEW_LINE, "\n",
    "#", "_", "W", "X", "C", "V", "B", "N", ".", ",", "/", "!", "\n",
    LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};

static const lv_buttonmatrix_ctrl_t azerty_uc_ctrl[] = {
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 5, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, LV_BUTTONMATRIX_CTRL_CHECKED | 7,
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 6, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, LV_BUTTONMATRIX_CTRL_CHECKED | 6,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 2, LV_BUTTONMATRIX_CTRL_CHECKED | 2, 6, LV_BUTTONMATRIX_CTRL_CHECKED | 2, LV_KEYBOARD_CTRL_BUTTON_FLAGS | 2
};

void ui_azerty_keyboard(lv_obj_t *kb)
{
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, azerty_lc_map, azerty_lc_ctrl);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, azerty_uc_map, azerty_uc_ctrl);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
}

/* a key at x, y (in keys), @w keys wide, @label on it, @k what it types */
static void key(lv_obj_t *card, int x, int y, int w, int h, const char *label, int k, bool hi)
{
    lv_obj_t *t = ui_box(card, x, y, w, h), *l;

    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    ui_tile_style(t, hi ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_obj_add_event_cb(t, on_key, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    l = ui_text(t, &ui_font_bold_16, UI_FG, label);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
}

void ui_entry_open(const char *title, enum ui_entry_kind kind, const char *initial, int max,
                   void (*done)(const char *text))
{
    static const char *const rows[4] = { "1234567890", "AZERTYUIOP", "QSDFGHJKLM", "WXCVBN/-" };
    lv_obj_t *card, *box;
    char b[2] = { 0, 0 };

    max_len = max > UI_ENTRY_MAX ? UI_ENTRY_MAX : max;
    for (len = 0; initial && initial[len] && len < max_len; len++)
        text[len] = initial[len];
    card = ui_popup_push(X, Y, W, H, title, closed);
    done_cb = done;

    box = ui_box(card, 170, 4, W - 182, 24);
    ui_panel_style(box, 4, 0x0A0E14, 0x0A0E14, UI_EDGE);
    field = ui_text(box, &ui_font_bold_16, UI_AMBER, "");
    lv_obj_align(field, LV_ALIGN_RIGHT_MID, -8, 0);

    if (kind == UI_ENTRY_DIGITS) {      /* 1 2 3 / 4 5 6 / 7 8 9 / DEL 0, ENT beside */
        static const char digits[12] = "123456789\b0";

        for (int i = 0; i < 11; i++) {
            int x = 14 + i % 3 * 84, y = TOP + i / 3 * 48;      /* 4 rows of 42 */

            b[0] = digits[i];
            if (digits[i] == '\b')
                key(card, x, y, 78, 42, "DEL", '\b', false);
            else if (i < 11)
                key(card, x, y, 78, 42, b, digits[i], false);
        }
        key(card, 266, TOP, 90, 3 * 48 - 6, "ENT", '\n', true);
        ui_popup_place_return(266, TOP + 3 * 48, 90, 42);       /* under ENT */
    } else {
        for (int r = 0; r < 4; r++)
            for (int c = 0; rows[r][c]; c++) {
                b[0] = rows[r][c];
                key(card, LEFT + c * GX, TOP + r * GY, KW, KH, b, rows[r][c], false);
            }
        key(card, LEFT + 8 * GX, TOP + 3 * GY, GX + KW, KH, "DEL", '\b', false);
        key(card, LEFT, TOP + 4 * GY, 5 * GX + KW, KH, "SPACE", ' ', false);
        key(card, LEFT + 6 * GX, TOP + 4 * GY, GX + KW, KH, "ENT", '\n', true);
        ui_popup_place_return(LEFT + 8 * GX, TOP + 4 * GY, GX + KW, KH);   /* the last two */
    }
    show();
}
