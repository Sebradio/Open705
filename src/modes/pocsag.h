/* POCSAG 512 / 1200 / 2400 baud pager decoder (pocsag.c, modes.h dv_pocsag).
 * Strictly filters and exposes ONLY clear alphanumeric messages. */
#ifndef POCSAG_H
#define POCSAG_H

#include <stdint.h>

#define POCSAG_LOG_MAX  24
#define POCSAG_TXT_MAX  96

struct pocsag_msg {
    uint32_t ric;                       /* 21-bit pager address (RIC) */
    uint16_t baud;                      /* 512, 1200, or 2400 */
    uint8_t  func;                      /* 0..3 */
    uint32_t tick_ms;                   /* timestamp (ticks / TICKS_PER_MS) */
    char     text[POCSAG_TXT_MAX];      /* NUL-terminated clear alphanumeric text */
};

struct pocsag_stats {
    uint32_t syncs;                     /* POCSAG sync codewords found */
    uint32_t words;                     /* valid BCH(31,21) codewords */
    uint32_t bad_bch;                   /* uncorrectable codewords */
    uint32_t msgs_alpha;                /* clear alphanumeric messages kept */
    uint32_t msgs_dropped;              /* numeric / binary / non-clear dropped */
};

extern struct pocsag_stats pocsag_stats;

/* Thread-safe message ring access (newest first: idx 0 = latest) */
int      pocsag_msg_count(void);
uint32_t pocsag_msg_seq(void);
int      pocsag_msg_get(int newest_idx, struct pocsag_msg *out);
void     pocsag_msg_clear(void);

#endif
