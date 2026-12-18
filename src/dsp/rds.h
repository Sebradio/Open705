/* RDS, the SHARC's part (rds.c): the 57 kHz subcarrier to 6 kHz complex
   baseband for the ARM. */
#ifndef RDS_H
#define RDS_H

#define RDS_TAG_I 0x18          /* slot 0 word tags (bits 31..24) */
#define RDS_TAG_Q 0x19

void rds_reset(void);
void rds_mix(float x, float *i, float *q);      /* a composite sample (192 kHz) mixed down */
void rds_frame(float a, float b);       /* the frame's first FIR output, I and Q (wfm.c) */
int rds_word(void);                     /* the next word for the ARM, 0 if none */

#endif
