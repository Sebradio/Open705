/* The "ui" console command (ui_cmd.c) and what it asks of the gui task.
 * The console runs in the remote task, which owns the SD card; only the gui
 * task may call LVGL. So the command leaves a request here, and the gui
 * task (main.c) takes it on its next 100 ms round. */
#ifndef UI_CMD_H
#define UI_CMD_H

#include "remote.h"

/* "ui touch|key|dial": inputs as if from the panel, for testing without
 * a hand on the radio; the gui task takes them with the real ones */
#include "input.h"
int ui_inject_get(struct input_event *e);
/* the same from the web page (wifi/web.h), in the Wi-Fi task: "touch
 * down|move|up X Y", "key NAME", "dial NAME STEPS"; 0 if not one */
int ui_remote_input(char *line);

/* "ui main|debug|demo|nodemo": taken, and set back to 0, by the gui task */
enum { UI_REQ_NONE, UI_REQ_MAIN, UI_REQ_DEBUG, UI_REQ_DEMO, UI_REQ_NODEMO, UI_REQ_HISTORY };
extern volatile int ui_request;

/* A new layout: the remote task fills ui_layout_text (an empty string: the
 * built-in one) and sets WANTED; the gui task builds it, writes what came
 * of it in ui_layout_result and sets DONE. */
enum { UI_LAYOUT_IDLE, UI_LAYOUT_WANTED, UI_LAYOUT_DONE };
extern volatile int ui_layout_state;
extern char ui_layout_text[];
extern char ui_layout_result[96];

extern const struct remote_command ui_commands[];
extern const int ui_n_commands;
void ui_cmd_started(void);              /* remote task, card open: \IC-705\LAYOUT.JSN if there */

#endif
