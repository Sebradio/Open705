/* Memory / Zone and VFO Range Scanner (scan.c). */
#ifndef APP_SCAN_H
#define APP_SCAN_H

#include <stdint.h>

enum scan_kind { SCAN_OFF = 0, SCAN_MEM = 1, SCAN_VFO = 2 };
enum scan_resume { SCAN_RES_2S = 0, SCAN_RES_5S = 1, SCAN_RES_HOLD = 2, SCAN_RES_N = 3 };

struct scan_state {
    enum scan_kind kind;
    enum scan_resume resume;
    int zone;                   /* SCAN_MEM: -1 all zones, >=0 specific zone */
    int dv_only;                /* SCAN_MEM: 1 = digital/TETRA channels only */
    int chan_idx;               /* SCAN_MEM: current channel index */
    uint32_t vfo_lo, vfo_hi;    /* SCAN_VFO: range, Hz */
    uint32_t vfo_step;          /* SCAN_VFO: step, Hz */
    uint32_t vfo_cur;           /* SCAN_VFO: current frequency, Hz */
    int vfo_mode;               /* SCAN_VFO: RADIO_* */
    int sq_db;                  /* S-meter stop threshold (dB over S9, default -30 = S4) */
    int paused;                 /* 1: signal detected, holding on frequency */
    uint32_t hits;              /* total stops since scan started */
};

extern struct scan_state scan;

/* Start / stop / control (safe from GUI or console) */
int  scan_start_mem(int zone, int dv_only);
int  scan_start_vfo(uint32_t lo_hz, uint32_t hi_hz, uint32_t step_hz, int mode);
void scan_stop(void);
void scan_skip_current(void);   /* force step to next channel/freq while paused */
void scan_set_resume(enum scan_resume r);
void scan_set_sq_db(int db);
int  scan_active(void);

/* Called periodically (~100 ms) from gui_task */
void scan_poll(void);

const char *scan_resume_name(enum scan_resume r);

#endif /* APP_SCAN_H */
