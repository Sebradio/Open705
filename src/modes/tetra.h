/* TETRA TMO / DMO digital voice and signalling receiver for Open705.
 * Clear-voice ACELP playback via OpenACELP + libtetra (receive-only). */
#ifndef OPEN705_TETRA_H
#define OPEN705_TETRA_H

#include <stdbool.h>
#include <stdint.h>
#include "modes.h"

#define TETRA_UI_NEIGHBOURS 7

struct tetra_neighbour_info {
    uint32_t freq_hz;
    uint16_t carrier;
    uint16_t la;
    uint8_t load;
};

struct tetra_status {
    bool sync;
    bool dmo;
    bool dmo_only;
    bool follow_en;
    bool following;
    uint32_t home_hz;
    uint32_t cur_hz;

    /* TMO cell / DMO channel */
    bool have_cell;
    bool have_sysinfo;
    bool air_encryption;
    uint16_t mcc;
    uint16_t mnc;
    uint16_t la;
    uint16_t main_carrier;
    uint8_t colour_code;
    uint8_t system_code;
    uint8_t load;
    uint32_t dl_freq_hz;
    uint32_t ul_freq_hz;
    uint8_t n_neighbours;
    struct tetra_neighbour_info neighbour[TETRA_UI_NEIGHBOURS];

    /* DMO relay / channel */
    uint8_t dmo_comm;
    uint8_t dmo_chan;
    uint16_t dmo_relay;
    uint32_t dmo_master_ssi;

    /* Active call */
    bool in_call;
    bool voice;
    bool call_group;
    bool call_encrypted;
    uint8_t call_ts;        /* active timeslot 1..4, 0 if unknown */
    uint8_t call_slots;     /* bitmap bit 0 = TN1 */
    uint8_t call_circuit;   /* 0 = speech */
    uint16_t call_id;
    uint16_t call_carrier;
    uint32_t call_dst;
    uint32_t call_talker;

    /* Latest SDS / LIP / Status message */
    uint32_t sds_src;
    uint32_t sds_dst;
    uint32_t sds_count;
    char sds_text[48];

    /* Demodulator and decoder counters */
    unsigned phase_err;
    int carrier_hz;
    int clock_ppm;
    uint32_t crc_ok;
    uint32_t dmo_crc_ok;
    uint32_t dmo_bursts;
    uint32_t reacquired;
    uint32_t realigned;
    uint32_t speech_ok;
    uint32_t speech_bad;
    uint32_t retunes;
    uint32_t samples;
};

void tetra_mode_get_status(struct tetra_status *out);
void tetra_mode_set_follow(int on);
void tetra_mode_set_dmo_only(int on);
void tetra_mode_reset(void);
const char *tetra_mcc_country(uint16_t mcc);

#endif /* OPEN705_TETRA_H */
