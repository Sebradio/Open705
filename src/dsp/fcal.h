/* The carrier's IQ for the ARM's reference calibration (fcal.c). */
#ifndef FCAL_H
#define FCAL_H

#include "rx.h"

#define FCAL_TAG_I 0x1B         /* slot 0 word tags (bits 31..24) */
#define FCAL_TAG_Q 0x1C

/* the 72 word: 72000001 on, 72000000 off */
void fcal_command(int w);
/* every input frame: the word for the ARM's slot 0, 0 none */
int fcal_frame(const struct rx_frame *f);

#endif
