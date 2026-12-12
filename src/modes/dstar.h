/* D-STAR on the ARM (dstar.c): receiver and transmitter, the mode
 * dv_dstar (modes.h). */
#ifndef DSTAR_H
#define DSTAR_H
#include <stdint.h>

struct dstar_stats {
    uint32_t syncs, lost, headers, headers_bad, syncs_missed, voice, calls;
    uint32_t tx_starts, tx_frames, underruns;
    int tx_peak;
};
extern struct dstar_stats dstar_stats;

#endif
