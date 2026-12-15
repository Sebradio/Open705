/* RDS, the ARM's part (rds.c): the SHARC's 6 kHz complex baseband of the
 * 57 kHz subcarrier (src/dsp/rds.c) to the station's name, text, type and
 * time. */
#ifndef RDS_H
#define RDS_H

#include <stdint.h>

#define RDS_TAG_I 0x18          /* the SHARC's slot 0 word tags (dsp/rds.h) */
#define RDS_TAG_Q 0x19

struct rds_state {
    /* what the station sends */
    int pi;                     /* the programme identification, -1 none yet */
    int pty;                    /* the programme type, 0..31, -1 none yet */
    int tp, ta, ms;             /* traffic programme, traffic announcement, music/speech */
    char ps[9];                 /* the programme service name, 8 characters */
    unsigned ps_have;           /* PS segments received since the last clear, bits 0..3 */
    char rt[65];                /* the radio text, up to 64 characters */
    int rt_ab;                  /* its A/B flag, -1 none yet */
    int ct_valid;               /* the clock time, local: */
    int ct_year, ct_mon, ct_day, ct_hour, ct_min;
    /* how the receiver is doing */
    uint32_t samples;           /* complex samples taken */
    uint32_t bits;              /* data bits decoded */
    uint32_t blocks_ok, blocks_bad;
    uint32_t blocks_fixed;      /* bad but mended (a burst of 5 bits or fewer) */
    uint32_t groups;
    uint32_t syncs;             /* times block sync was found */
    int synced;
    float level;                /* the baseband's mean magnitude, SHARC units */
    float freq_hz;              /* the Costas loop's frequency */
    float chip_hz;              /* the chip clock's rate (2375 nominal) */
    float same0, same1;         /* same-sign rates of the two pairings (0 right, ~0.5 wrong) */
    uint32_t align_flips;       /* times the pairing changed */
    float pi_pow, pq_pow;       /* power in I and in Q after the Costas loop (AGC'd) */
    uint32_t group_count[32];   /* by type and version: 2 * type + B */
};

extern struct rds_state rds;

void rds_start(void);                   /* its task (the VFP's) */
void rds_sample(int tag, int16_t s);    /* scope_rx.c's words, in order (any task) */
void rds_clear(void);                   /* a new station: forget it all */

#endif
