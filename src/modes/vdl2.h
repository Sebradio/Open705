/* VDL Mode 2 (VDL2 — VHF Digital Link Mode 2, D8PSK 31.5 kbps) RX decoder (vdl2.c).
 *
 * Consumes 24 kHz complex (I, Q) pairs from src/dsp/armlink.c (RX_VDL2),
 * demodulates ICAO Annex 10 D8PSK bursts (10.5 ksym/s), applies LFSR
 * descrambling, 25-bit header FEC, block deinterleaving, RS(255,249) error
 * correction, HDLC/AVLC framing, and feeds decoded ACARS-over-VDL2 and
 * AVLC/GSIF frames into the shared aviation log (acars.h). */
#ifndef VDL2_H
#define VDL2_H

#include <stdint.h>

struct vdl2_stats {
    uint32_t preambles;                 /* D8PSK 16-symbol preambles detected */
    uint32_t hdr_ok;                    /* valid 25-bit FEC headers */
    uint32_t hdr_bad;                   /* rejected headers */
    uint32_t rs_ok;                     /* RS(255,249) blocks passed */
    uint32_t rs_fixed;                  /* RS bytes corrected */
    uint32_t rs_bad;                    /* RS blocks uncorrectable */
    uint32_t avlc_ok;                   /* valid CRC-16 AVLC frames */
    uint32_t avlc_bad;                  /* CRC-16 mismatches */
    uint32_t acars_ok;                  /* ACARS-over-VDL2 frames decoded */
};

extern struct vdl2_stats vdl2_stats;

/* Synthesizes a 24 kHz complex I/Q VDL2 D8PSK burst carrying an ACARS-over-VDL2
 * message (with 1 injected byte error to verify RS(255,249) correction) and
 * verifies full decode (returns 0 on PASS). */
int vdl2_self_test(void);

#endif
