/* Experiment: a test pattern from the ARM to the SHARC on DCR_PLAY
 * (SSIF0's transmit, play_tx.c). */
#ifndef PLAY_TX_H
#define PLAY_TX_H

#include <stdint.h>

struct play_stats {
    int on;
    uint32_t halves, restarts;          /* halves sent; restarts after a stall */
    uint32_t samples, resets;           /* sound: samples put; the writer set again */
    uint32_t overs;                     /* sound after a gap: placed AHEAD again */
    uint32_t ssisr, chstat, crsa;       /* the registers at the last poll */
};
extern struct play_stats play_stats;

void play_start(void);                  /* after scope_start(): its clocks and modules */
void play_stop(void);
void play_poll(void);                   /* every 10 ms */
int play_lag(void);                     /* the round trip, words; -1 none */
/* Sound to the SHARC (its main.c play_take(), play_audio): the ring zeroed
 * and started (again only if the pattern ran); then 48 kHz samples, about
 * 20 ms after now (play_tx.c AHEAD). Returns the samples taken (0: not started) */
void play_audio_start(void);
int play_audio_put(const int16_t *s, int n);
/* A transmitter's frequency (src/dsp/armlink.h) at 48000 / step: each
 * sample in a word tagged 2, then step - 1 frames of zeros; as
 * play_audio_put() otherwise (after play_audio_start()) */
int play_tx_put(const int16_t *s, int n, int step);
/* how far ahead of the DMA the writer is, ms: the time what was put last
 * takes to reach the SHARC */
int play_ahead_ms(void);

#endif
