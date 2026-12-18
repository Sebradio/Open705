/* The web page (web.c): an HTTP server on port 80 with the console, the
 * radio's screen and its controls, for at most WEB_BROWSERS browsers at
 * once. It runs with the network console (CONSOLE in WIFI.TXT) and asks
 * for the same password. The console reads and writes through web_links
 * (remote_add_link); the Wi-Fi task's calls are in web_server.h. */
#ifndef WEB_H
#define WEB_H

#include <stdint.h>

#define WEB_PORT     80
#define WEB_BROWSERS 2

struct remote_link;
extern const struct remote_link web_links[WEB_BROWSERS];

/* a control from the page, run in the Wi-Fi task: "touch down|move|up X
 * Y", "key NAME", "dial NAME STEPS" (NAME's spaces as '_'); 0 if it was
 * not one. The app gives it (ui_cmd.c). */
void web_set_input(int (*input)(char *line));

int web_browsers(void);                 /* how many have the page open */
/* the receive audio, a 16 kHz sample (scope_rx.h scope_audio_sample: the
 * radio task) */
void web_audio_sample(int16_t s);
/* in stereo, after each sample, its right channel's (the sample was the
 * left) */
void web_audio_right(int16_t s);
/* the same audio for the TCI server (tci.h audio_count, audio_at): the
 * samples so far, and one of the last AUDIO_N (2 s) of them */
uint32_t web_audio_count(void);
int16_t web_audio_at(uint32_t i);

#endif
