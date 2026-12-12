/* The status words to the ARM: the S-meter, and the version replies.
   status.c has the details. */

#ifndef STATUS_H
#define STATUS_H

/* One command word: 1 if it was the ARM's poll (80000000) or a version
   request (E000000k), which status.c answers; 0 for any other. */
int status_command(int w);

/* One audio frame's signal power, for the S-meter: the receive
   machine's (rx.h, power), full scale 1. */
void status_frame(float p);

#endif
