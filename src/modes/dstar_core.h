/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

// D-STAR digital voice (DV) layer 2, from JARL's D-STAR standard (STD 7.0; dstar/facts.md): the radio header, the
// voice frames and their slow data from the demodulated bits (dstar_demod.c). No OS, no hardware; also built on the
// PC (dstar/c). Model: dstar/py/dstar.py.
#ifndef DSTAR_CORE_H
#define DSTAR_CORE_H

#include <stdbool.h>
#include <stdint.h>

#define DSTAR_HEADER_BYTES 41 // flags 1-3, RPT2, RPT1, YOUR, MY1 (8 each), MY2 (4), P_FCS
#define DSTAR_HEADER_BITS  660 // coded: (41 x 8 + 2) x 2
#define DSTAR_FRAME_BITS   96  // a voice frame (72 bits AMBE) + its slow data (24 bits), 20 ms
#define DSTAR_MSG_LEN      20  // the slow data's text message

// the header's fields (offsets in the 41 bytes)
enum { DSTAR_H_FLAGS = 0, DSTAR_H_RPT2 = 3, DSTAR_H_RPT1 = 11, DSTAR_H_YOUR = 19, DSTAR_H_MY1 = 27, DSTAR_H_MY2 = 35 };

typedef enum {
    DSTAR_RX_NONE,
    DSTAR_RX_HEADER, // a radio header decoded: header, header_ok (P_FCS), header_metric
    DSTAR_RX_VOICE,  // a voice frame: voice, voice_n (0: the one with the data sync), slow; and from the slow data
                     // header_resent (header refreshed from it), msg_new (msg complete and changed)
    DSTAR_RX_END,    // the end pattern
    DSTAR_RX_LOST,   // data syncs missed: hunting again
} dstar_rx_event_t;

typedef struct {
    uint64_t sh;           // the last bits, the newest lowest
    uint8_t state;         // hunting, the header, voice frames
    uint16_t pos;          // bits of the header / the frame collected
    uint8_t voice_n;       // the frame being collected: 0 .. 20, 0 the one with the data sync
    uint8_t misses;        // data syncs missed in a row
    bool hunted;           // the header being read was found hunting (its sync's last 24 bits only)
    uint8_t late_sync_errors; // voice frames found hunting (late): the bits of their data sync wrong
    uint8_t buf[83];       // the header's 660 bits / a frame's 96, packed (bit i: buf[i / 8] bit i % 8)
    // the last results
    uint8_t header[DSTAR_HEADER_BYTES];
    bool header_ok;
    uint16_t header_metric; // coded bits the Viterbi went against
    uint8_t voice[9];       // the AMBE frame as on air (ambe_dec_frame_dstar())
    uint8_t slow[3];        // its slow data, descrambled (the sync frame's: as received)
    bool sync_ok;           // voice_n 0: its slow data was the data sync
    // the slow data: 6-byte blocks of two frames (1+2, 3+4, ... 19+20), the first byte the mini header
    uint8_t block[6];
    uint8_t msg_buf[DSTAR_MSG_LEN];
    uint8_t msg_have;       // the message's 4 parts received (bits)
    char msg[DSTAR_MSG_LEN + 1]; // the last message complete, NUL terminated
    bool msg_new;
    uint8_t resend[48];     // the header resent in the slow data (mini header 0x5X: X bytes)
    uint8_t resend_n;
    bool header_resent;
    // counters
    uint32_t headers, headers_bad, frames, syncs_missed, lost, ends, resent;
} dstar_rx;

void dstar_rx_init(dstar_rx *r);
void dstar_rx_reset(dstar_rx *r); // hunting again
dstar_rx_event_t dstar_rx_bit(dstar_rx *r, int bit);

// header text field (8 or 4 characters) as a string: trailing spaces cut (out: n + 1 bytes)
void dstar_field(const uint8_t *in, int n, char *out);

// The radio header (41 bytes, P_FCS included) <-> its 660 bits on the air (each bit a byte); decode returns the
// coded bits the Viterbi went against, *ok the P_FCS
void dstar_header_encode(const uint8_t h[DSTAR_HEADER_BYTES], uint8_t bits[DSTAR_HEADER_BITS]);
int dstar_header_decode(const uint8_t *packed660, uint8_t h[DSTAR_HEADER_BYTES], bool *ok);
// P_FCS over the first 39 bytes into bytes 39, 40
void dstar_header_fcs(uint8_t h[DSTAR_HEADER_BYTES]);

/* transmit */
#define DSTAR_SYNC_BITS 15 // the frame sync
#define DSTAR_END_BITS  48 // the end pattern
extern const uint8_t dstar_frame_sync[DSTAR_SYNC_BITS]; // one bit a byte, as sent
extern const uint8_t dstar_end_pattern[DSTAR_END_BITS];
// A header: the callsigns space padded (my2 4 characters, the others 8), P_FCS; flag 1 bit 6 (via a repeater) unless
// rpt1 is DIRECT
void dstar_header_make(uint8_t h[DSTAR_HEADER_BYTES], const char *my1, const char *my2, const char *your,
                       const char *rpt1, const char *rpt2);
// The slow data of voice frame n of a transmission (0: the first after the header), as sent: every 21st the data
// sync; else the message (msg, up to 20 characters; NULL or "": none) in even superframes (frames 1 - 8), the header
// resent (no FEC, mini headers 0x55 .. 0x51) in odd ones (frames 1 - 18), or every one without a message; 0x66 filler
void dstar_tx_slow_data(const uint8_t h[DSTAR_HEADER_BYTES], const char *msg, uint32_t n, uint8_t out[3]);
// bytes -> bits, each byte LSB first (as sent)
void dstar_bits_of(const uint8_t *bytes, int n_bytes, uint8_t *bits);

#endif
