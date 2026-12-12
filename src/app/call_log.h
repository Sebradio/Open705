/* The RX HISTORY: the last digital voice calls received (call_log.c).
 *
 * Every call that ends (drivers/call_rx.c) is kept here, whether the call
 * display is on or not: the newest CALL_LOG_N, newest first, in RAM and
 * in \IC-705\CALLLOG.BIN on the card. The GUI task adds and reads; the
 * remote task, the card's owner, loads the file at start-up and writes it
 * a while after a change.
 *
 * There is no clock yet: an entry's time is the program's uptime, with
 * the start count (settings.starts) it belongs to, so the list can say
 * how long ago a call of this start was. */
#ifndef CALL_LOG_H
#define CALL_LOG_H

#include <stdint.h>
#include "call_rx.h"

#define CALL_LOG_N    100
#define CALL_LOG_FILE "CALLLOG.BIN"

struct call_entry {
    uint32_t start;                     /* settings.starts when it was heard */
    uint32_t at_s;                      /* uptime then, seconds */
    uint32_t hz;                        /* the frequency */
    uint32_t src, dst;                  /* as struct call */
    uint16_t len_s;                     /* how long it lasted */
    uint8_t mode;                       /* CALL_DSTAR .. */
    uint8_t flags;                      /* CALL_GROUP | ... */
    uint8_t have_ids;
    int8_t sig_db;                      /* the strongest S-meter reading, dB over S9 */
    int16_t x1, x2;
    char text[CALL_T_N][CALL_TEXT_MAX + 1];
};

/* @c as an entry: heard at @hz, @sig_db its strongest signal (any task) */
void call_log_make(const struct call *c, uint32_t hz, int sig_db, struct call_entry *e);

/* the GUI task */
void call_log_add(const struct call_entry *e);
int call_log_count(void);
int call_log_get(int i, struct call_entry *out);       /* 0 the newest; 1, or 0 past the end */
void call_log_clear(void);
uint32_t call_log_seq(void);            /* changes with the list */

/* the remote task */
void call_log_load(void);               /* once the card is open */
void call_log_poll(void);               /* a change left alone a while: to the card */

#endif
