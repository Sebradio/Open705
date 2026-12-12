/* M17 on the ARM (m17.c): receiver and transmitter, the mode dv_m17
 * (modes.h). */
#ifndef M17_H
#define M17_H
#include <stdint.h>
#include "modes.h"

#define M17_RATE LINK_RATE      /* 5 samples a symbol (modes.h) */

struct m17_stats {
    uint32_t rx_samples, syncs, lsfs, streams, stream_bad, calls;
    uint32_t tx_starts, tx_frames, underruns;
    int tx_peak;                        /* the transmit audio's peak (Q15) since asked */
};
extern struct m17_stats m17_stats;

#endif
