/* A popup: a full-screen dimming layer on LVGL's top layer, the card in
 * it. Closing deletes the layer and so everything in the card.
 *
 * Popups stack: one pushed over another lies on top of it, the one under
 * it still in sight (a lighter dimming between them) but out of reach of
 * touches; closing the top one leaves it as it was. */
#include "popup.h"
#include "theme.h"

struct level {
    lv_obj_t *dim;                      /* the popup's layer */
    lv_obj_t *ret;                      /* its return key */
    ui_popup_closed_cb closed;
    struct level *under;                /* the popup under it, 0 for the first */
};
static struct level *top;               /* the open popup, 0 when none; as many as are pushed */

static void on_dim_click(lv_event_t *e)
{
    if (top && lv_event_get_target(e) == top->dim)  /* the dimmed screen, not the card */
        ui_popup_close();
}

/* the return key's icon, as on the stock screens: an arrow pointing left
 * along the top, turning down and back along the bottom */
static void draw_return(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_draw_line_dsc_t line;
    lv_draw_arc_dsc_t arc;
    lv_draw_triangle_dsc_t tri;
    lv_area_t a;
    int cx, cy;

    lv_obj_get_coords(o, &a);
    cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
    lv_draw_line_dsc_init(&line);
    line.color = ui_c(UI_FG);
    line.width = 3;
    line.p1.x = cx - 7, line.p1.y = cy - 6, line.p2.x = cx + 5, line.p2.y = cy - 6;
    lv_draw_line(layer, &line);
    line.p1.x = cx + 5, line.p1.y = cy + 6, line.p2.x = cx - 6, line.p2.y = cy + 6;
    lv_draw_line(layer, &line);
    lv_draw_arc_dsc_init(&arc);
    arc.color = ui_c(UI_FG);
    arc.width = 3;
    arc.center.x = cx + 5, arc.center.y = cy;
    arc.radius = 7;
    arc.start_angle = 270, arc.end_angle = 90;     /* the right half, top to bottom */
    lv_draw_arc(layer, &arc);
    lv_draw_triangle_dsc_init(&tri);
    tri.bg_color = ui_c(UI_FG);
    tri.p[0].x = cx - 14, tri.p[0].y = cy - 6;
    tri.p[1].x = cx - 6, tri.p[1].y = cy - 13;
    tri.p[2].x = cx - 6, tri.p[2].y = cy + 1;
    lv_draw_triangle(layer, &tri);
}

void ui_return_icon(lv_obj_t *o)
{
    lv_obj_add_event_cb(o, draw_return, LV_EVENT_DRAW_MAIN_END, 0);
}

static void on_close(lv_event_t *e)
{
    ui_popup_close();
}

lv_obj_t *ui_popup_open(int x, int y, int w, int h, const char *title, ui_popup_closed_cb closed)
{
    ui_popup_close_all();
    return ui_popup_push(x, y, w, h, title, closed);
}

lv_obj_t *ui_popup_push(int x, int y, int w, int h, const char *title, ui_popup_closed_cb closed)
{
    lv_obj_t *dim, *card, *t, *ret;
    struct level *l = lv_malloc(sizeof *l);

    LV_ASSERT_MALLOC(l);
    dim = ui_box(lv_layer_top(), 0, 0, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_bg_opa(dim, top ? LV_OPA_30 : LV_OPA_60, 0);  /* over another: lighter */
    lv_obj_set_style_bg_color(dim, lv_color_black(), 0);
    lv_obj_add_flag(dim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(dim, on_dim_click, LV_EVENT_CLICKED, 0);

    card = ui_box(dim, x, y, w, h);
    ui_panel_style(card, 12, 0x121824, 0x1E2838, UI_CYAN);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);   /* touches on it stay on it */
    t = ui_text(card, &ui_font_bold_18, UI_CYAN, title);
    lv_obj_set_pos(t, 12, 5);

    /* the return key at the card's bottom right, as the stock screens have
     * it (EXIT and a tap outside the card close it too) */
    ret = ui_box(card, 0, 0, UI_POPUP_RETURN_W, UI_POPUP_RETURN_H);
    lv_obj_align(ret, LV_ALIGN_BOTTOM_RIGHT, -10, -8);
    lv_obj_set_ext_click_area(ret, 4);
    ui_panel_style(ret, 6, UI_KEY, UI_KEY_HI, UI_CYAN);
    lv_obj_add_flag(ret, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(ret, ui_c(0x34445C), LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_color(ret, ui_c(0x222E40), LV_STATE_PRESSED);
    ui_return_icon(ret);
    lv_obj_add_event_cb(ret, on_close, LV_EVENT_CLICKED, 0);
    l->dim = dim;
    l->ret = ret;
    l->closed = closed;
    l->under = top;
    top = l;
    return card;
}

void ui_popup_close(void)
{
    struct level *l = top;
    ui_popup_closed_cb cb;

    if (!l)
        return;
    top = l->under;
    cb = l->closed;
    /* later, not now: this may run in an event of something in the card */
    lv_obj_add_flag(l->dim, LV_OBJ_FLAG_HIDDEN);
    lv_obj_delete_async(l->dim);
    lv_free(l);
    if (cb)
        cb();
}

void ui_popup_close_all(void)
{
    while (top)
        ui_popup_close();
}

void ui_popup_place_return(int x, int y, int w, int h)
{
    if (!top)
        return;
    lv_obj_set_align(top->ret, LV_ALIGN_TOP_LEFT);     /* it was at the bottom right */
    lv_obj_set_pos(top->ret, x, y);
    lv_obj_set_size(top->ret, w, h);
}

bool ui_popup_is_open(void)
{
    return top != 0;
}
