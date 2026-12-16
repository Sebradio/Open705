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

/* the tiles' light line along the top: a 1 px border, top side only, just
 * inside the edge, so its ends bend down with the corners; its colour in
 * the event's user data */
static void draw_tile_light(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_draw_rect_dsc_t d;
    lv_area_t a;

    lv_obj_get_coords(o, &a);
    lv_area_increase(&a, -1, -1);
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.radius = lv_obj_get_style_radius(o, 0) - 1;
    d.border_width = 1;
    d.border_side = LV_BORDER_SIDE_TOP;
    d.border_color = ui_c((uint32_t)(uintptr_t)lv_event_get_user_data(e));
    lv_draw_rect(lv_event_get_layer(e), &d, &a);
}

void ui_tile_style(lv_obj_t *o, enum ui_tile_look look)
{
    static const struct { uint32_t top, bottom, light, edge, pressed; } looks[] = {
        [UI_TILE_NORMAL] = { 0x4A566C, 0x161C26, 0x7C8AA2, 0x020408, 0x5C6A84 },
        [UI_TILE_CYAN]   = { 0x4CA8F0, 0x144C9C, 0xA8D8FF, 0x04183C, 0x70BCF8 },
        [UI_TILE_AMBER]  = { 0xC88A28, 0x5C3C08, 0xFFD890, 0x2C1C04, 0xDCA040 },
        [UI_TILE_OFF]    = { 0x262E3A, 0x12161E, 0x343C4A, 0x020408, 0x262E3A },
    };

    ui_panel_style(o, UI_TILE_RADIUS, looks[look].bottom, looks[look].top, looks[look].edge);
    lv_obj_set_style_bg_color(o, ui_c(looks[look].pressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_color(o, ui_c(looks[look].bottom), LV_STATE_PRESSED);
    lv_obj_remove_event_cb(o, draw_tile_light);        /* restyled: the new colour */
    lv_obj_add_event_cb(o, draw_tile_light, LV_EVENT_DRAW_MAIN_END,
                        (void *)(uintptr_t)looks[look].light);
}
