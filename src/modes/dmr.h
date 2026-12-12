/* DMR on the ARM (dmr.c): receiver and transmitter, the mode dv_dmr
 * (modes.h). */
#ifndef DMR_H
#define DMR_H
#include <stdint.h>

struct dmr_stats {
    uint32_t syncs, bursts, lost, headers, voice, bad_emb, calls;
    int32_t last_mse;                   /* the last voice burst's (Q8, level^2) */
    uint32_t tx_starts, tx_bursts, underruns;
    int tx_peak;
};
extern struct dmr_stats dmr_stats;

#endif
