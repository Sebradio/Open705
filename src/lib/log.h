/* The log (log.c): one place every program writes to, from power-on on.
 *
 * Every line has the same form:
 *
 *       12.345 I dsp    SHARC running, SD, 153084 bytes, 704 ms
 *
 * seconds since the log began (power-on), a level letter (E error,
 * W warning, I information, D debugging), the part of the program, the
 * text. In a .c file:
 *
 *     #define LOG_TAG "dsp"               before including log.h
 *     LOGI("SHARC running, %s", from);    no newline: the log adds it
 *
 * The lines are kept in a ring in RAM at RAM_LOG that BOOT.BIN and
 * APP.BIN both use and neither clears, so APP.BIN's log goes on from
 * BOOT.BIN's, and after a crash BOOT.BIN still has what APP.BIN wrote.
 * Only a cold start of BOOT.BIN begins a new log. The console prints it
 * ("log"), and as it is written ("log on").
 *
 * Safe from any task and from interrupts; no FreeRTOS. */
#ifndef LOG_H
#define LOG_H

#include <stdint.h>

enum log_level { LOG_ERROR, LOG_WARN, LOG_INFO, LOG_DEBUG };

/* First in main(), before anything that may log. @fresh: begin a new log
 * (BOOT.BIN after power-on); else go on with the one in RAM, if there is
 * a sound one. */
void log_init(int fresh);

void log_write(enum log_level level, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

#ifndef LOG_TAG
#define LOG_TAG "-"
#endif
#define LOGE(...) log_write(LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGW(...) log_write(LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGI(...) log_write(LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGD(...) log_write(LOG_DEBUG, LOG_TAG, __VA_ARGS__)

/* The next whole line from position *@from on (advanced past it), NUL-
 * ended in @out (@max bytes; a longer line is cut); its length, 0 when
 * there is no more. A position that was overwritten moves on to the
 * oldest line kept. */
int log_read_line(uint32_t *from, char *out, int max);
uint32_t log_head(void);                /* the position after the last byte */
uint32_t log_oldest(void);              /* the first line still kept */
/* the level of a line log_read_line() gave */
enum log_level log_line_level(const char *line);

/* The clock's count wraps every 12 minutes; something must look at it
 * more often than that to keep the time right (the remote poll does). */
void log_tick(void);

#endif
