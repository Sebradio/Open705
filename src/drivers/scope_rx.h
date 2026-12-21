/* The band scope's data from the SHARC, on SSIF3 (scope_rx.c) */
#ifndef SCOPE_RX_H
#define SCOPE_RX_H

#include <stdint.h>

struct scope_stats {
    int on;
    uint32_t words;                     /* 32-bit words received */
    uint32_t restarts;                  /* the DMA had stopped */
    uint32_t marked01, marked10;        /* words with bits 31..30 = 01, 10 */
    uint32_t stale, broken;             /* sweeps dropped: old tag, cut short */
    uint32_t ssisr, chstat;             /* SSIF3 and DMA status, last seen */
    uint32_t settle_ms;                 /* a new span: its first sweep this late; 0 none yet */
    uint32_t sweep_ms;                  /* between the last two sweeps */
};
extern struct scope_stats scope_stats;

void scope_start(void);                 /* SSIF3 and its DMA, as stock */
void scope_poll(void);                  /* from the radio task, often */
int scope_newest(uint32_t *out, int n); /* the last @n words received */
int scope_use_ssif(int n);              /* experiments: SSIF 3 or 5 */
#define SCOPE_BINS 475                  /* a sweep, the lowest frequency first */
extern volatile uint32_t scope_sweeps;  /* counts the sweeps */
const uint8_t *scope_line(void);        /* the last sweep, 0..255 (0 = bottom) */
void scope_expect_tag(int tag);         /* only sweeps of the `30` word tagged so */
#define SCOPE_CAP 640
extern uint32_t scope_cap[SCOPE_CAP];   /* "scope cap": one burst */
extern volatile int scope_cap_n;
#define SCOPE_DV 4096                   /* the DSP's probe's words at most */
extern uint32_t scope_dv[SCOPE_DV];     /* "scope dv N": its words */
extern volatile int scope_dv_n;
/* Slot 0 words with bits 31..24 a tag and bits 23..8 a 16-bit sample:
 * the DSP's digital modes' signals for the ARM (src/dsp/armlink.c): the
 * discriminator while receiving, the transmit audio while transmitting,
 * at the rates of the 73 word (src/modes/modes.h). Handed to scope_rx_sample (from
 * scope_poll(), the radio task) if set. */
#define SCOPE_TAG_IQ_I 0x15
#define SCOPE_TAG_IQ_Q 0x16
#define SCOPE_TAG_RX  0x1D
#define SCOPE_TAG_MIC 0x1E
extern void (*scope_rx_sample)(int tag, int16_t s);
/* The same kind of words from src/dsp/fcal.c while the reference
 * calibration runs (radio_want_fcal): the carrier's I, then its Q, 1000
 * pairs a second. Handed to scope_fcal_sample if set. */
#define SCOPE_TAG_FCAL_I 0x1B
#define SCOPE_TAG_FCAL_Q 0x1C
extern void (*scope_fcal_sample)(int tag, int16_t s);
/* The receive audio for the web page (src/dsp/armlink.h, the 7F word;
 * radio_want_audio), 16 kHz: handed to scope_audio_sample if set. */
#define SCOPE_TAG_AUDIO 0x1A
extern void (*scope_audio_sample)(int16_t s);
/* In stereo (WFM), after each such word, its right channel's: the 1A
 * word is then the left. Handed to scope_audio_right if set. */
#define SCOPE_TAG_AUDIO_R 0x17
extern void (*scope_audio_right)(int16_t s);
/* WFM's RDS subcarrier as 6 kHz complex baseband (src/dsp/rds.c): an I
 * word, then its Q; handed to scope_rds_sample if set. */
#define SCOPE_TAG_RDS_I 0x18
#define SCOPE_TAG_RDS_Q 0x19
extern void (*scope_rds_sample)(int tag, int16_t s);

/* "fpga check": fpga/rtl/patterns.sv's SPORT4A, as the SHARC copies it to
 * SSIF5, checked word by word while scope_check.on: in one slot the ID,
 * in the other the frame count, one up each frame (bits 31..8), the low
 * byte 0. The slot is the ID's, taken from the first ID seen. */
struct scope_check {
    volatile int on;
    uint32_t id;                        /* the ID to expect */
    uint32_t frames;                    /* count words checked */
    uint32_t ids;                       /* ID words seen */
    uint32_t bad_count, bad_id;         /* count words not one up; ID slot words not the ID */
    uint32_t first_want, first_got;     /* the first count word that was wrong */
    uint32_t first_at;                  /* ... after this many good ones */
    int id_slot;                        /* -1 until the first ID */
    int have_last;
    uint32_t last;                      /* the last count, bits 23..0 */
};
extern struct scope_check scope_check;

/* "fpga snap": one burst of fpga/rtl/adc_snap.sv's samples, as the SHARC
 * copies SPORT4A to SSIF5: a word {5A, sample, 00} starts a burst, then
 * {5B, sample, 00} for the other 4095. scope_snap.state: 1 waits for the
 * start, 2 collects, 3 done (0 idle). */
#define SCOPE_SNAP 4096
struct scope_snap {
    volatile int state;
    int n;
    uint16_t s[SCOPE_SNAP];             /* the samples, as adc_in.sv's raw */
};
extern struct scope_snap scope_snap;

#endif
