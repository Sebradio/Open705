/* The link to the sub-CPU (sublink.c). Any task: one frame at a time. */
#ifndef SUBLINK_H
#define SUBLINK_H

#include <stdint.h>

#define SUBLINK_REGS 64                 /* its block as it reports it */

void sublink_start(void);               /* what the stock firmware sends at power-on */
void sublink_write(unsigned first, const uint8_t *v, int n);  /* its registers @first.. */
void sublink_command(uint8_t c);
void sublink_recent(void);              /* log the frames sent lately */
/* if it has something for us: fetch it into the block; 1 if something came */
int sublink_poll(void);
const uint8_t *sublink_regs(void);      /* its block as last reported */

struct sublink_stats {
    unsigned sent, acked;               /* frames to it, and those it acknowledged */
    unsigned received, bad;             /* frames from it, and those not understood */
    unsigned idle;                      /* times it asked but had nothing ready */
    unsigned blocks;                    /* whole blocks from it (0x00.., its version
                                           included): it does so after a start-up */
};
const struct sublink_stats *sublink_stats(void);

/* held while a frame goes out or comes in; nests. Also for a caller whose
 * read-then-write must not be split (radio_sub2_send). */
void sublink_lock(void);
void sublink_unlock(void);

#endif
