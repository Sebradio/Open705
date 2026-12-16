/* A chip: an LVGL label with a background, a border and centred text. */
#include "chip.h"
#include "theme.h"

lv_obj_t *ui_chip_create(lv_obj_t *parent, const lv_font_t *font, int x, int y, int w, int h,
                         const char *text)
{
    lv_obj_t *c = ui_text(parent, font, UI_FG, text);

    lv_obj_set_pos(c, x, y);
    lv_obj_set_height(c, h);
    if (w)
        lv_obj_set_width(c, w);
    else
        lv_obj_set_style_pad_hor(c, 4, 0);
    /* the text centred vertically: the label's own top padding */
    lv_obj_set_style_pad_top(c, (h - lv_font_get_line_height(font)) / 2, 0);
    lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(c, LV_LABEL_LONG_CLIP);   /* one line, never wrapped */
    lv_obj_set_style_radius(c, 4, 0);
    ui_chip_set_look(c, UI_CHIP_ON);
    return c;
}

void ui_chip_set_look(lv_obj_t *c, enum ui_chip_look look)
{
    if (look == UI_CHIP_KEY || look == UI_CHIP_KEY_ON) {   /* touched: looks a key */
        ui_tile_style(c, look == UI_CHIP_KEY_ON ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_set_style_text_color(c, ui_c(UI_FG), 0);
        return;
    }
    static const struct { uint32_t text, bg, edge; uint8_t filled, outlined; } looks[] = {
        [UI_CHIP_OFF]     = { UI_FAINT, 0,        UI_EDGE_DIM, 0, 1 },
        [UI_CHIP_ON]      = { UI_FG,    0,        UI_EDGE,     0, 1 },
        [UI_CHIP_CYAN]    = { UI_BG0,   UI_CYAN,  0,           1, 0 },
        [UI_CHIP_GREEN]   = { UI_BG0,   UI_GREEN, 0,           1, 0 },
        [UI_CHIP_OUTLINE] = { UI_CYAN,  0,        UI_CYAN,     0, 1 },
        [UI_CHIP_GREY]    = { UI_BG0,   UI_DIM,   0,           1, 0 },
    };

    lv_obj_set_style_text_color(c, ui_c(looks[look].text), 0);
    lv_obj_set_style_bg_opa(c, looks[look].filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(c, ui_c(looks[look].bg), 0);
    lv_obj_set_style_border_width(c, looks[look].outlined, 0);
    lv_obj_set_style_border_color(c, ui_c(looks[look].edge), 0);
}

void ui_chip_set_text(lv_obj_t *c, const char *text)
{
    if (lv_strcmp(lv_label_get_text(c), text))
        lv_label_set_text(c, text);
}
