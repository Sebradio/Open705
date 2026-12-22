/* The digital voice call being received, from the SHARC (call_rx.c).
 *
 * The digital modes (src/modes, dv_call.c) post what they decode of a
 * call (its IDs, callsigns, a D-STAR message) as the words the SHARC's
 * machines sent in SSIF3's slot 0 before the modes moved to the ARM (bits
 * 31..29 = 001; scope_rx.c still hands such words here); call_rx_poll() ends a call the DSP stopped telling
 * about. The UI copies the call with call_rx_get(), and takes the calls
 * that ended with call_rx_ended(). */
#ifndef CALL_RX_H
#define CALL_RX_H

#include <stdint.h>

/* the DSP's mode codes (src/dsp/rx.h) */
#define CALL_DSTAR  0x20
#define CALL_DMR    0x21
#define CALL_YSF    0x22
#define CALL_P25    0x23
#define CALL_M17    0x24
#define CALL_NXDN48   0x25
#define CALL_NXDN96   0x26
#define CALL_TETRA    0x27

/* flags (callinfo.h's CI_F_*) */
#define CALL_GROUP 1            /* to a talk group */
#define CALL_CRYPT 2            /* encrypted */
#define CALL_ALL   4            /* to all */

/* the text fields (callinfo.h's CI_T_*) */
enum { CALL_T_SRC = 1, CALL_T_DST, CALL_T_SFX, CALL_T_RPT1, CALL_T_RPT2, CALL_T_MSG, CALL_T_ALIAS, CALL_T_N };
#define CALL_TEXT_MAX 24

struct call {
    int active;                 /* being received */
    int mode;                   /* CALL_DSTAR .. */
    int have_ids;               /* src, dst, x1, x2 below are set */
    int flags;                  /* CALL_GROUP | ... */
    uint32_t src, dst;          /* DMR, NXDN, P25: the IDs */
    int x1, x2;                 /* DMR: timeslot, colour code; NXDN: RAN; P25: the NAC's bytes */
    char text[CALL_T_N][CALL_TEXT_MAX + 1];    /* by field; "" when not known */
    uint32_t start_ms, last_ms; /* when it began, when the DSP last spoke of it */
};

void call_rx_word(uint32_t w);          /* a slot-0 word with bits 31..29 = 001 */
/* Called for each voice frame the DSP passes on (CI_FRAME: codec 1 AMBE+2,
 * 2 D-STAR AMBE, 9 bytes; 3 IMBE, 18; 4 Codec 2, 8 and 1 to play it or 0),
 * from the task that runs call_rx_word() */
extern void (*call_rx_frame)(int codec, const uint8_t *b, int n);
void call_rx_poll(uint32_t now_ms);     /* often: the clock, and timeouts */
/* A message as the DSP's callinfo carries them (type CI_ALIVE 1, CI_END 2,
 * CI_IDS 3, CI_TEXT 4; the payload, at most POST_MAX bytes), from the
 * ARM's own receivers (another task): handled by the next call_rx_poll().
 * 0 if the queue was full. */
#define POST_MAX 60
int call_rx_post(int type, const uint8_t *p, int n);

/* the call now (active or the last one) into *out, and a count that
 * changes with it (never 0); 0 when it was changing: *out unusable, ask
 * again later */
uint32_t call_rx_get(struct call *out);

/* 1 while a call is being received (for the RX LED: no copy, no wait) */
int call_rx_active(void);

/* clear any active call immediately (mode switch / MMDVM isolation) */
void call_rx_clear(void);

/* the calls ended since the last call, oldest first: 1 and *out, or 0 */
int call_rx_ended(struct call *out);

/* counters, for "call" */
struct call_rx_stats {
    uint32_t words, messages, bad, lost;        /* bad: the check byte; lost: a word missing */
    uint32_t calls;
};
extern struct call_rx_stats call_rx_stats;

#endif
