/* Memory channels and named zones (\IC-705\MEMORY.BIN, mem.c).
 *
 * Binary file layout (little-endian, fixed-size records, CRC-32 checked):
 *   Header (16 bytes):
 *     0..7   "IC705MEM"
 *     8      u8  version (1)
 *     9      u8  n_zones (1..MEM_MAX_ZONES)
 *     10..11 u16 n_chans (0..MEM_MAX_CHANS)
 *     12..15 u32 CRC-32 of payload [16..end)
 *   Payload:
 *     n_zones * struct mem_zone (16 bytes each)
 *     n_chans * struct mem_chan (88 bytes each)
 *
 * Only the remote task touches the SD card: mem_load() in card_ready(),
 * mem_poll() in card_poll(), mem_save() on shutdown/reboot and "mem save".
 * All getters/setters are safe from any FreeRTOS task. */
#ifndef APP_MEM_H
#define APP_MEM_H

#include <stdint.h>

#define MEM_FILE        "MEMORY.BIN"
#define MEM_VERSION     1
#define MEM_HEADER      16
#define MEM_MAX_ZONES   20
#define MEM_MAX_CHANS   250
#define MEM_NAME_LEN    16

/* Channel flags */
#define MEM_F_SKIP           0x01u  /* skip during scan */
#define MEM_F_RX_ONLY        0x02u  /* receive-only channel */
#define MEM_F_GROUP          0x04u  /* DMR/TETRA group call (vs private) */
#define MEM_F_TETRA_DMO      0x08u  /* TETRA DMO-only mode */
#define MEM_F_TETRA_NOFOLLOW 0x10u  /* TETRA Call-Follow OFF */
#define MEM_F_FILT_SOFT      0x20u  /* analog filter shape: SOFT (else SHARP) */

/* Duplex modes */
enum { MEM_DUP_SIMPLEX = 0, MEM_DUP_MINUS = 1, MEM_DUP_PLUS = 2, MEM_DUP_SPLIT = 3 };

struct mem_zone {
    char name[MEM_NAME_LEN];            /* NUL-terminated */
};

/* Fixed 88-byte on-disk and in-RAM channel record (4-byte aligned fields) */
struct mem_chan {
    char     name[MEM_NAME_LEN];        /*  0..15  channel label (NUL-terminated) */
    uint32_t rx_hz;                     /* 16..19  receive frequency, Hz */
    uint32_t tx_hz;                     /* 20..23  transmit frequency, Hz (0 = simplex) */
    uint8_t  mode;                      /* 24      RADIO_LSB .. RADIO_TETRA */
    uint8_t  zone;                      /* 25      0 .. MEM_MAX_ZONES - 1 */
    uint8_t  flags;                     /* 26      MEM_F_* */
    uint8_t  dup;                       /* 27      MEM_DUP_* */
    uint16_t filter_hz;                 /* 28..29  IF filter width, Hz (0 = default) */
    uint8_t  step_idx;                  /* 30      tuning step index + 1 (0 = default) */
    uint8_t  preamp;                    /* 31      0 = keep, 1..4 = RADIO_PAMP1..ATT + 1 */
    uint8_t  tx_power;                  /* 32      0 = keep, 1..100 % */
    uint8_t  dm_cc;                     /* 33      DMR CC / M17 CAN / YSF DG-ID / NXDN RAN */
    uint8_t  dm_ts;                     /* 34      DMR TS (0=any, 1=TS1, 2=TS2) */
    uint8_t  dmr_bp_key;                /* 35      DMR RF Motorola Basic Privacy key (0=OFF, 1..255) */
    uint16_t ctcss_tx;                  /* 36..37  TX CTCSS in 0.1 Hz (e.g. 885 = 88.5 Hz) */
    uint16_t ctcss_rx;                  /* 38..39  RX CTCSS in 0.1 Hz (0 = none) */
    uint16_t p25_nac;                   /* 40..41  P25 NAC (e.g. 0x293, 0 = any) */
    uint16_t pad1;                      /* 42..43  0 */
    uint32_t tg;                        /* 44..47  DMR / P25 / NXDN / TETRA TG or SSI */
    char     dstar_ur[9];               /* 48..56  D-STAR UR or M17 DST (8 chars + NUL) */
    char     dstar_rpt1[9];             /* 57..65  D-STAR RPT1 (8 chars + NUL) */
    char     dstar_rpt2[9];             /* 66..74  D-STAR RPT2 (8 chars + NUL) */
    uint8_t  reserved[13];              /* 75..87  zeroed */
};

_Static_assert(sizeof(struct mem_zone) == 16, "mem_zone size");
_Static_assert(sizeof(struct mem_chan) == 88, "mem_chan size");

/* Remote task (SD card owner) */
void mem_load(void);
int  mem_reload(void);                  /* re-read MEMORY.BIN from SD card; 0 or E_ code */
int  mem_save(void);                    /* immediate write to SD card; 0 or E_ code */
void mem_poll(void);                    /* delayed write + async requests from GUI */
void mem_request_reload(void);          /* safe from any task */
void mem_request_save(void);            /* safe from any task */

/* Thread-safe queries and edits (any task) */
int      mem_count(void);
int      mem_zone_count(void);
uint32_t mem_seq(void);                 /* incremented on every change */
int      mem_get(int idx, struct mem_chan *out);
int      mem_set(int idx, const struct mem_chan *ch);
int      mem_add(const struct mem_chan *ch);        /* returns new index, or -1 if full */
int      mem_delete(int idx);
int      mem_toggle_skip(int idx);
void     mem_clear(void);

int      mem_zone_get(int z, char *name, int size);
int      mem_zone_set(int z, const char *name);
int      mem_zone_add(const char *name);

/* Recall & capture */
int  mem_apply(int idx);                /* tune radio to channel @idx; 0 on ok, -1 invalid */
int  mem_add_current(int zone);         /* save current VFO into @zone; returns index or -1 */
int  mem_active(void);                  /* active memory index, or -1 in VFO */
void mem_clear_active(void);            /* called when user tunes VFO manually */

const char *mem_mode_name(int mode);    /* short mode name for display / console */

#endif /* APP_MEM_H */
