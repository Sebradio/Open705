/* The vocoders' task and the console's "voc" command (voc_cmd.c). */
#ifndef VOC_CMD_H
#define VOC_CMD_H

#include <stdint.h>

void voc_start(void);                   /* before the scheduler */
int cmd_voc(int argc, char **argv);

/* Feed digital voice from Wi-Fi DV Gateway (thread-safe, non-blocking). */
void voc_feed_frame(int codec, const uint8_t *b, int n);
void voc_feed_dmr_burst(const uint8_t burst[33]);
void voc_feed_ysf_frame(const uint8_t frame[120], int reset);
void voc_set_rf_mute(int on);           /* mute RF demod while DV GW streams */
int voc_audio_level(void);              /* 0..18 live decoded vocal VU level */

#endif
