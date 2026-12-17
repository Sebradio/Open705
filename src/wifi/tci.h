/* TCI, receive only (tci.c): Expert Electronics' Transceiver Control
 * Interface, a WebSocket (RFC 6455) of text commands and binary audio, as
 * SDR programs and WSJT-X speak it. What a client may do here: read and
 * set the frequency and the mode, read the S-meter, and take the receive
 * audio. Everything that would transmit (trx:0,true, tune, drive, CW,
 * TX audio) is refused, and so is the IQ stream, which the radio does not
 * give the ARM.
 *
 * This part knows neither the sockets nor the radio: a connection is a
 * struct tci_client that bytes go into (tci_input) and whole frames come
 * out of (tci_poll, then out[out_off..out_len] to the socket); the radio
 * is struct tci_ops. The server (tci_server.c) owns both, in the Wi-Fi
 * task. */
#ifndef TCI_H
#define TCI_H

#include <stdint.h>

#define TCI_PORT    40001               /* TCI's usual */
#define TCI_IN      1024                /* the handshake, or one frame of at most 512 */
#define TCI_OUT     16384               /* frames to send: an audio one is at most 8260 */
#define TCI_CMD     256                 /* one command */

/* the radio, as a client is told it */
struct tci_radio {
    uint32_t hz;
    const char *mode;                   /* TCI's name, lower case: "usb" */
    int dbm_x10;                        /* the S-meter, 0.1 dBm */
    int meter_valid;
};

struct tci_ops {
    void (*get)(struct tci_radio *now);
    int (*tune)(uint32_t hz);           /* 1: asked of the radio; 0: it cannot */
    int (*mode)(const char *name);      /* TCI's name, lower case; the same */
    /* the receive audio, AUDIO_RATE samples a second: how many so far (a
     * free-running count) and one of them, from the last half second */
    uint32_t (*audio_count)(void);
    int16_t (*audio_at)(uint32_t i);
    /* for the first message */
    const char *device;                 /* "IC-705" */
    const char *modulations;            /* "AM,LSB,USB,CW,NFM,WFM" */
    uint32_t hz_min, hz_max;
};
#define TCI_AUDIO_RATE 16000            /* the audio_at samples; clients get 8 to 48 kHz */

struct tci_client {
    int active;                         /* a TCP connection */
    int open;                           /* upgraded: TCI from here on */
    int closed;                         /* the client said goodbye (a close frame) */
    uint32_t started, heard, ping_at, meter_at;
    uint8_t in[TCI_IN + 1];
    unsigned in_len;
    char cmd[TCI_CMD];
    unsigned cmd_len;
    int fragmented;                     /* a text message continues in the next frame */
    uint8_t out[TCI_OUT];
    unsigned out_off, out_len;          /* what the socket has still to take */
    struct tci_radio told;              /* what this client was last told */
    /* the audio stream */
    int audio, format, channels, samples, rate;
    uint32_t src, phase, count;         /* the next source sample; between it and the one after */
    int sensors;
    unsigned interval;                  /* ms between S-meter readings */
};

struct tci_stats {
    unsigned packets;                   /* audio frames queued */
    unsigned skips;                     /* the stream fell behind: audio left out */
    unsigned refused;                   /* commands not done */
    unsigned dropped;                   /* clients closed for a fault or a stall */
};
extern struct tci_stats tci_stats;

void tci_setup(const struct tci_ops *ops);
/* a new connection: nothing until its handshake */
void tci_start(struct tci_client *c, uint32_t now_ms);
/* what came from the socket; 0: close it */
int tci_input(struct tci_client *c, const uint8_t *p, unsigned n, uint32_t now_ms);
/* often (every 20 ms or so): changes of the radio, the S-meter, the audio
 * and the keep-alive into out; 0: close it */
int tci_poll(struct tci_client *c, uint32_t now_ms);

#endif
