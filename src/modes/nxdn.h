/* NXDN48 and NXDN96 on the ARM (nxdn.c): receiver and transmitter, the
 * modes dv_nxdn48 and dv_nxdn96 (modes.h). */
#ifndef NXDN_H
#define NXDN_H
#include <stdint.h>

struct nxdn_stats {
    uint32_t frames, lich_bad, sacchs, facchs, voice, calls, lost, hunts;
    uint32_t tx_starts, tx_frames, underruns;
    int tx_peak;
};
extern struct nxdn_stats nxdn_stats;

void nxdn_set_mem_cfg(uint16_t tg, uint8_t ran);
void nxdn_clear_mem_cfg(void);

#endif
