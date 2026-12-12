/* The band scope (scope.c): the FPGA's scope samples on SPORT3A in, the
   stock program's sweep words out on SPORT6B to the ARM. */

#ifndef SCOPE_H
#define SCOPE_H

void scope_start(void);         /* tables; once, before the first frame */
void scope_command(int w);      /* the ARM's 30 and 31 words: span, tag */

/* One 48 kHz frame of SPORT3A (i: slot 0, q: slot 1); returns the word
   for SPORT6B's slot 1. Makes a sweep when a block is in. */
int scope_frame(int i, int q);

#endif
