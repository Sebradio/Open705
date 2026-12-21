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

/* Per-channel memory override (cleared automatically in VFO / MMDVM mode).
 * Motorola Basic Privacy (bp_key: 0=OFF, 1..255) is strictly per-channel DMR RF. */
void dmr_set_mem_cfg(uint32_t tg, uint8_t cc, uint8_t ts, uint8_t priv, uint8_t bp_key);
void dmr_clear_mem_cfg(void);
uint8_t dmr_active_bp_key(void);

/* Repeater mode (ETSI TS 102 361-1/-2):
 *   dmr_tx_repeater: 0 = simplex DMO, 1 = TDMA repeater voice, 2 = CSBK 0x38 wake-up
 *   dmr_tx_lead_ms:  TX turn-on lead time compensation (ms, default 65) */
extern volatile int dmr_tx_repeater;
extern int dmr_tx_lead_ms;
int      dmr_tx_timeslot(void);         /* active TX slot: 0 = TS1, 1 = TS2 */
int      dmr_bs_recent(uint32_t max_age_ms);
uint32_t dmr_bs_seq(void);
uint32_t dmr_bs_slot_wait_ms(int want_ts, int tx_lead_ms);

#endif
