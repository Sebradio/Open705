/* The CW keyer: the paddle from the ARM, the key's envelope and the side
   tone, a sample at a time (keyer.c). */

#ifndef KEYER_H
#define KEYER_H

/* the 68 word, ours: 68 0k vvvv, setting k to v (keyer.c lists them) */
void keyer_config(int w);
/* the 69 word, ours: 69 00 00 0p, the paddle now: bit 0 dot (the tip, a
   straight key), bit 1 dash (the ring); the ARM has swapped them already
   for a reversed paddle */
void keyer_paddle(int w);

/* One 48 kHz sample: @transmitting, the 00 word's transmit bit. Returns
   the key's envelope, 0..1 (shaped by the rise time). */
float keyer_frame(int transmitting);
/* 1 while the keyer is on (the ARM's CW mode): CW's carrier follows the
   envelope then, else the transmit bit alone (tx.c) */
int keyer_on(void);
float keyer_env(void);          /* keyer_frame()'s last */
/* this sample's side tone, to add to the speaker's sound */
float keyer_side(void);
/* while transmitting with BK-IN: 1 the keyer still wants the
   transmitter (sending, or within BK-IN's delay of the last element), 0
   done; -1 not keying (no BK-IN, or not CW): status.c's subtype 2 */
int keyer_hold(void);

#endif
