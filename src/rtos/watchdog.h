/* The watchdog of FreeRTOS programs and the way back to BOOT.BIN
 * (watchdog.c). */
#ifndef WATCHDOG_H
#define WATCHDOG_H

#define WATCHDOG_SECONDS 5

void watchdog_start(void);              /* the remote task, before its loop */
void watchdog_feed(void);               /* the remote task, every round */
/* switching off: the tasks stop, and POWER may be held for long */
void watchdog_stop(void);

/* Everything stops; BOOT.BIN starts again in remote mode and shows @why.
 * From anywhere: a task, an interrupt, an exception (start.S). */
void __attribute__((noreturn)) rtos_recover(const char *why);

#endif
