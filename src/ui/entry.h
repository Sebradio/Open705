/* Typing a value in (entry.c): a popup with keys, pushed over whatever is
 * open (popup.h), which stays in sight under it.
 *
 *   UI_ENTRY_CALL    a call sign: 1..0, Q..P, A..L and /, Z..M and -,
 *                    DEL, SPACE, ENT (SET > My Station, the mock-up F)
 *   UI_ENTRY_DIGITS  a number: 1..9, 0, DEL, ENT
 *
 *   MY CALL SIGN                          [      VA3BPF_ ]
 *   [1][2][3][4][5][6][7][8][9][0]
 *   [Q][W][E][R][T][Y][U][I][O][P]
 *   [A][S][D][F][G][H][J][K][L][/]
 *   [Z][X][C][V][B][N][M][-][ DEL ]
 *   [       SPACE       ][ ENT ][return]
 *
 * ENT calls @done with what was typed (it may be empty) and closes it; the
 * return key, a touch outside or EXIT close it without. */
#ifndef UI_ENTRY_H
#define UI_ENTRY_H

#include "lvgl.h"

enum ui_entry_kind { UI_ENTRY_CALL, UI_ENTRY_DIGITS };

#define UI_ENTRY_MAX 16                 /* the most characters there can be */

/* @title over it, @initial in the field, at most @max characters */
void ui_entry_open(const char *title, enum ui_entry_kind kind, const char *initial, int max,
                   void (*done)(const char *text));

/* Apply French AZERTY lower/upper keymaps to an LVGL keyboard widget */
void ui_azerty_keyboard(lv_obj_t *kb);

#endif
