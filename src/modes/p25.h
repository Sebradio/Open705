/* P25 Phase 1 on the ARM (p25.c): receiver and transmitter, the mode
 * dv_p25 (modes.h). */
#ifndef P25_H
#define P25_H
#include <stdint.h>

struct p25_stats {
    uint32_t syncs, lost, units, ldus, lc_bad, voice, calls;
    uint32_t last_nac;
    uint32_t tx_starts, tx_ldus, underruns;
    int tx_peak;
};
extern struct p25_stats p25_stats;

void p25_set_mem_cfg(uint16_t tg, uint16_t nac);
void p25_clear_mem_cfg(void);

#endif
