/* The reference oscillator's calibration against a time station (refcal.c):
 * CHU or WWV/WWVH, whose carriers are on their frequency to far better
 * than we can measure.
 *
 * refcal_start() runs it in the task "refcal":
 *   1. scan: each station of refcal_stations[] in AM, its S-meter read;
 *   2. the strongest one whose carrier stands clear of the noise is used;
 *   3. its carrier's offset is measured (src/dsp/fcal.c sends the IQ;
 *      a spectrum finds the carrier, then its phase over 10 s gives the
 *      offset to a few mHz), the trim changed by it, again, until the
 *      error is under REFCAL_GOOD_PPB or the trim's step is the limit;
 *   4. the trim is kept in SETTINGS.BIN (main.c loads it at the start).
 * The frequency and mode it was on are restored at the end. */
#ifndef REFCAL_H
#define REFCAL_H

#include <stdint.h>

struct refcal_station {
    uint32_t hz;
    const char *name;
};
#define REFCAL_STATIONS 9
extern const struct refcal_station refcal_stations[REFCAL_STATIONS];

#define REFCAL_GOOD_PPB 50              /* done when the error is under this */

enum { REFCAL_IDLE, REFCAL_SCAN, REFCAL_MEASURE, REFCAL_DONE, REFCAL_FAILED, REFCAL_STOPPED };

struct refcal_state {
    volatile int state;                 /* REFCAL_* */
    volatile int progress;              /* 0..100 */
    volatile int scan_at;               /* the station being scanned, -1 none */
    volatile int level[REFCAL_STATIONS];    /* its S-meter (0x100 about S9); -1 not read */
    volatile int station;               /* the station measured, -1 none */
    volatile int snr_db;                /* its carrier above the noise round it */
    volatile int have;                  /* the figures below hold a measurement */
    volatile int off_mhz;               /* the carrier's offset, mHz */
    volatile int err_ppb;               /* the reference's error, parts per 10^9 (+: high) */
    volatile int trim_old, trim_new;    /* the trim before, and now */
    volatile int round;                 /* measurements made */
    volatile unsigned seq;              /* changes with every change above */
    char msg[48];                       /* what it is doing, or why it stopped */
};
extern struct refcal_state refcal;

void refcal_init(void);                 /* its task */
void refcal_start(void);                /* any task; nothing if it runs */
void refcal_stop(void);                 /* any task: the trim as it was before */
int refcal_busy(void);
/* by hand (the REF ADJUST page's MAIN dial): the trim moved @steps */
void refcal_move(int steps);
void refcal_save(void);                 /* the trim now into SETTINGS.BIN */
int refcal_saved(void);                 /* the trim SETTINGS.BIN holds; -1 none */

#endif
