/* The Bluetooth module (bt.c). */
#ifndef BT_H
#define BT_H

#include <stdint.h>

struct bt_state {
    int on;                     /* powered, its UART on */
    int booted;                 /* it sent its start message (15) */
    int paired;                 /* entries in its paired list (0C answers) */
    uint8_t addr[6];            /* the first of them */
    int link_events;            /* 16 / 17 frames: connections it made or lost */
    uint8_t link[16];           /* the last of them, its data */
    int link_n;
    int other;                  /* frames not for us (a data device's CI-V) */
    int stray;                  /* bytes outside a frame */
    int overruns;
    volatile unsigned rx_irqs, rx_bytes;    /* the receive interrupt's runs, bytes it took */
    int restarts;               /* times it switched itself off and was started again */
    int connected;              /* the headset is connected (as far as its frames tell) */
    int audio;                  /* the audio link (SCO) is up */
    int link_auto;              /* open the audio link when audio is wanted (console "bt link") */
    volatile int ptt;           /* the headset's PTT button held (1E frames) */
    int volume;                 /* the headset's volume level (21 frames), not used yet */
    int log_frames;             /* log every frame in and out ("BT >", "BT <"): console "bt log" */
};

extern struct bt_state bt;
extern volatile uint8_t radio_sub2_bt;      /* sub-CPU register 2's BT bits */
extern volatile uint8_t radio_sub2_sent;    /* what radio.c last wrote there */

void bt_init(void);             /* the BT task (once, from APP.BIN) */
void bt_start(void);            /* power it (again) and start it: it reconnects */
void bt_stop(void);             /* tell it, then power it off */
void bt_off_wait(uint32_t ms);   /* for the radio's power-off: the module told and off, @ms at most */
void bt_send(uint8_t cmd, const uint8_t *data, int n);     /* a frame FE F1 cmd data FD */
int bt_request(const uint8_t *cmd_data, int n);     /* the same from another task */
int bt_ptt(void);               /* a headset's PTT is pressed */

#endif
