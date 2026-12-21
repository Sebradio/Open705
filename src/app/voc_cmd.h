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
void voc_feed_p25_u88(const uint8_t u11[11]);
void voc_feed_nxdn_frame(const uint8_t f33[33]);
void voc_set_rf_mute(int on);           /* mute RF demod while DV GW streams */
int voc_audio_level(void);              /* 0..18 live decoded vocal VU level */

/* MMDVM Wi-Fi TX (0 W RF): SHARC streams 8 kHz mic -> voc_task encodes -> cb */
void voc_net_tx_set_cb(void (*cb)(int proto, const uint8_t *b, int n, int eot));
void voc_net_tx_start(int proto, int dstar_codec);
void voc_net_tx_stop(void);
int  voc_tx_audio_level(void);          /* 0..18 live mic VU level while TX */
int  voc_aprs_self_test(void);          /* run APRS AFSK loopback test inside voc_task */
int  voc_acars_self_test(void);         /* run ACARS MSK loopback test inside voc_task */
int  voc_vdl2_self_test(void);          /* run VDL2 D8PSK+RS loopback test inside voc_task */

#endif
