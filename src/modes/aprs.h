/* APRS 1200 baud (Bell 202 AFSK + AX.25) RX/TX modem (aprs.c, modes.h dv_aprs). */
#ifndef APRS_H
#define APRS_H

#include <stdint.h>

#define APRS_MAX_STATIONS 40
#define APRS_LOG_MAX      16
#define APRS_COMMENT_MAX  64

struct aprs_station {
    char     call[12];                  /* e.g. "F4XYZ-7" */
    int32_t  lat_e6, lon_e6;            /* degrees * 1e6 */
    int      has_pos;                   /* 1 if valid lat/lon */
    char     sym_table, sym_code;       /* APRS symbol (e.g. '/' '>') */
    char     comment[APRS_COMMENT_MAX];
    uint32_t tick_ms;                   /* last heard timestamp */
    uint16_t rx_count;
};

struct aprs_pkt {
    char     src[12];
    char     dst[12];
    char     info[80];
    uint32_t tick_ms;
};

struct aprs_stats {
    uint32_t rx_frames;                 /* valid CRC-16 AX.25 frames */
    uint32_t rx_crc_bad;                /* rejected CRC mismatches */
    uint32_t rx_pos;                    /* frames with decoded GPS position */
    uint32_t tx_beacons;                /* APRS beacons transmitted */
};

extern struct aprs_stats aprs_stats;

/* Configurable beacon parameters (comment / symbol / fallback position when indoors) */
extern char    aprs_beacon_comment[48];
extern char    aprs_sym_table;          /* default '/' */
extern char    aprs_sym_code;           /* default '[' (portable/human) or '>' (car) */
extern int32_t aprs_manual_lat_e6;      /* used if no live GPS fix (0 = none) */
extern int32_t aprs_manual_lon_e6;
extern int     aprs_auto_min;           /* 0 = off, 5, 10, 15 min periodic beacon */
extern volatile int aprs_audio_mon;     /* 1 = play 1200 baud APRS audio on speaker (SQL gated) */

/* Thread-safe accessors (GUI / console) */
int      aprs_station_count(void);
uint32_t aprs_seq(void);
int      aprs_station_get(int idx, struct aprs_station *out); /* newest first */
int      aprs_pkt_count(void);
int      aprs_pkt_get(int newest_idx, struct aprs_pkt *out);
void     aprs_clear(void);

/* Inject a demo/test station or run internal AFSK loopback self-test */
int      aprs_self_test(void);

#endif
