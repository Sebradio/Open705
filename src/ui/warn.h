/* A warning the radio gives of itself while transmitting (warn.c): a
 * bubble over the scope (a triangle, the reason, a second line) and a tag
 * at the top right. The PA's protection uses it (radio_ui.c): "SWR 3.2:
 * power reduced", "10 W -> 1.1 W", tag "SWR 3.2". */
#ifndef UI_WARN_H
#define UI_WARN_H

/* show or change the bubble (@second may be 0) and the tag (0: none) */
void ui_warn_show(const char *first, const char *second, const char *tag);
/* take both away */
void ui_warn_hide(void);

#endif
