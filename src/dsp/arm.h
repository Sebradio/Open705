/* The ARM's command words to the SHARC (docs/ic705/DSP.md, "RSPI3 words
   after boot"): 32-bit, MSB first, one chip select each. The top byte says
   what a word is about, e.g. 50 80 80 vv the AF gain. arm.c has how they
   arrive. */

#ifndef ARM_H
#define ARM_H

/* SPIB on: from here on the words are received. */
void arm_start(void);

/* The next command word into *w: 1 if there was one, 0 if not (yet).
   now: the audio frame count, for dropping a part word (arm.c). Call it
   often: at least once per audio frame. While a status frame waits for
   the ARM it watches for the frame's end and returns 0.
   Commands come only while no frame is being sent. */
int arm_word(int now, int *w);

/* A status frame for the ARM: P7_6 goes high, and the ARM clocks it out.
   n must be 1 (arm.c: longer frames were not seen to end), a word that
   ends a frame: type 1, 2, 8, 9 or F. */
void arm_send(const int *w, int n);

/* 1 while a status frame waits for the ARM */
int arm_sending(void);

#endif
