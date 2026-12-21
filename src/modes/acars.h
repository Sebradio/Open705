/* ACARS VHF AM-MSK (2400 bps, ARINC 618) RX decoder + shared Aviation log (acars.c).
 *
 * Also receives decoded ACARS-over-VDL2 and AVLC frames from vdl2.c so both
 * ACARS and VDL2 share a clean aircraft table and message feed for the UI & map. */
#ifndef ACARS_H
#define ACARS_H

#include <stdint.h>

#define ACARS_MAX_CRAFT 32
#define ACARS_MAX_MSGS  24
#define ACARS_TEXT_MAX  96

enum {
    AV_SRC_ACARS = 0,
    AV_SRC_VDL2  = 1,
    AV_SRC_GSIF  = 2,
};

struct acars_msg {
    uint8_t  src;                       /* AV_SRC_ACARS / AV_SRC_VDL2 / AV_SRC_GSIF */
    char     mode;                      /* ARINC mode byte, e.g. '2' */
    char     reg[10];                   /* aircraft registration, e.g. "F-GKXY" */
    char     flight[10];                /* flight id, e.g. "AF1234" */
    char     label[4];                  /* 2-char label, e.g. "H1", "Q0", "XID" */
    uint32_t icao;                      /* 24-bit ICAO hex (VDL2), 0 if ACARS */
    int      has_pos;
    int32_t  lat_e6, lon_e6;
    char     text[ACARS_TEXT_MAX];
    uint32_t tick_ms;
};

struct acars_craft {
    uint8_t  src;
    char     id[12];                    /* reg if known, else 6-hex ICAO */
    char     flight[10];
    uint32_t icao;
    int      has_pos;
    int32_t  lat_e6, lon_e6;
    char     last_label[4];
    char     last_text[48];
    uint32_t tick_ms;
    uint16_t rx_count;
};

struct acars_stats {
    uint32_t rx_frames;                 /* valid ACARS VHF CRC-16 frames */
    uint32_t rx_crc_bad;                /* rejected CRC mismatches */
    uint32_t rx_fixed;                  /* 1-bit parity/CRC corrected frames */
    uint32_t rx_pos;                    /* frames with decoded lat/lon */
};

extern struct acars_stats acars_stats;
extern volatile int acars_audio_mon;    /* 1 = play AM audio on speaker (SQL gated) */

/* Thread-safe accessors (GUI / console) */
int      acars_msg_count(void);
int      acars_msg_get(int newest_idx, struct acars_msg *out);
int      acars_craft_count(void);
int      acars_craft_get(int newest_idx, struct acars_craft *out);
uint32_t acars_seq(void);
void     acars_clear(void);

/* Shared ingestion helpers used by vdl2.c */
void     acars_ingest_vdl2_acars(uint32_t icao, const uint8_t *buf, int len);
void     acars_ingest_vdl2_avlc(uint32_t src_icao, uint32_t dst_icao,
                                int is_gs, const char *label, const char *text,
                                int has_pos, int32_t lat_e6, int32_t lon_e6);

/* Synthesizes a 24 kHz MSK ACARS burst and verifies full decode (returns 0 on PASS) */
int      acars_self_test(void);

#endif
