/* The look of the radio's screens: the helpers of theme.h. */
#include "theme.h"

lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);

    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

lv_obj_t *ui_text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_remove_style_all(l);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, ui_c(colour), 0);
    lv_label_set_text(l, text);
    return l;
}

void ui_panel_style(lv_obj_t *o, int radius, uint32_t fill, uint32_t top, uint32_t edge)
{
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, ui_c(top), 0);
    lv_obj_set_style_bg_grad_color(o, ui_c(fill), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, ui_c(edge), 0);
    lv_obj_set_style_clip_corner(o, false, 0);
}

void ui_screen_style(lv_obj_t *scr)
{
    lv_obj_remove_style_all(scr);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, ui_c(UI_BG1), 0);
    lv_obj_set_style_bg_grad_color(scr, ui_c(UI_BG0), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
}

void ui_tile_style(lv_obj_t *o, enum ui_tile_look look)
{
    static const struct { uint32_t fill, top, edge; } looks[] = {
        [UI_TILE_NORMAL] = { 0x1C2432, 0x283244, 0x303C50 },
        [UI_TILE_CYAN]   = { 0x00788F, 0x28BEDC, UI_CYAN },
        [UI_TILE_AMBER]  = { 0x3C2C0A, 0x5A4210, UI_AMBER },
        [UI_TILE_OFF]    = { 0x141A24, 0x181F2A, 0x202834 },
    };

    ui_panel_style(o, 7, looks[look].fill, looks[look].top, looks[look].edge);
}
