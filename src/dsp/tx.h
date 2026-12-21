/* Transmit: the transmit IF's samples (tx.c). */

#ifndef TX_H
#define TX_H

void tx_test(int w);            /* the ARM's 7E word: a test signal */
void tx_tone(int w);
void tx_ctcss(int w);           /* 64 00 xxxx: FM TX CTCSS in 0.1 Hz (0 = off) */
/* the 6F word, ours: 6F 00 LLLL, SSB's and AM's peak, L / 32768 (0: the
   default); the ALC (tx.c) */
void tx_peak(int w);
/* the 6A word, ours: 6A 00 0E LL, COMP on (E 1) at level LL 0..10 */
void tx_comp(int w);
/* COMP's meter while transmitting with it, dB x 10 (0..200); -1 none */
int tx_comp_meter(void);
/* the 74 word (a test): 74 00 00 mm, the modulator of mode mm (rx.h)
   whatever the mode; 0: the mode's own. Bit 8 (74 00 01 mm): the
   digital modes' frequency inverted. */
void tx_force(int w);

/* One 48 kHz sample of the transmit IF, into *i, *q (slots 0, 1), for
   the receiver's mode code @mode (rx.h), the microphone's sample @mic;
   @on: the transmit bit. Ramps down after it goes off. */
void tx_frame(int on, int mode, float mic, float *i, float *q);

#endif
