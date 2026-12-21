/* YSF (System Fusion) on the ARM (ysf.c): receiver and transmitter, the
 * mode dv_ysf (modes.h). */
#ifndef YSF_H
#define YSF_H
#include <stdint.h>

struct ysf_stats {
    uint32_t syncs, lost, fichs, fich_bad, voice, voice_bad, calls;
    uint32_t last_fich;                 /* dt << 8 | fi << 4 | the sync's wrong dibits */
    uint32_t tx_starts, tx_frames, underruns;
    int tx_peak;
};
extern struct ysf_stats ysf_stats;

void ysf_set_mem_dgid(uint8_t dgid);
void ysf_clear_mem_cfg(void);

#endif
