/* Transmit: the transmit IF's samples (tx.c). */

#ifndef TX_H
#define TX_H

void tx_test(int w);            /* the ARM's 7E word: a test signal */
void tx_tone(int w);
/* the 74 word (a test): 74 00 00 mm, the modulator of mode mm (rx.h)
   whatever the mode; 0: the mode's own. Bit 8 (74 00 01 mm): the
   digital modes' frequency inverted. */
void tx_force(int w);

/* One 48 kHz sample of the transmit IF, into *i, *q (slots 0, 1), for
   the receiver's mode code @mode (rx.h), the microphone's sample @mic;
   @on: the transmit bit. Ramps down after it goes off. */
void tx_frame(int on, int mode, float mic, float *i, float *q);

#endif
