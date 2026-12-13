/* Interrupts for FreeRTOS programs: the GIC, and a table of handlers that
 * the FreeRTOS port's IRQ entry calls through (irq.c). */
#ifndef IRQ_H
#define IRQ_H

#include <stdint.h>

#define IRQ_COUNT 587                   /* RZ/A1H interrupt IDs 0..586 */

/* GIC priorities 0 (highest) .. 31. A handler that calls FreeRTOS (the
 * ...FromISR functions) must have configMAX_API_CALL_INTERRUPT_PRIORITY
 * (FreeRTOSConfig.h) or a larger number. */
#define IRQ_PRIO_TICK    30
#define IRQ_PRIO_DEFAULT 24

enum irq_trigger { IRQ_LEVEL, IRQ_EDGE };

void irq_init(void);                    /* everything off, the GIC on */
void irq_stop(void);                    /* everything off and ended, the GIC off */
/* @fn for interrupt @id from now on, enabled */
void irq_attach(unsigned id, void (*fn)(void), unsigned prio, enum irq_trigger trigger);
void irq_detach(unsigned id);
/* interrupt @id masked or not, its handler kept (a level interrupt whose
 * source is cleared later, by a task) */
void irq_enable(unsigned id, int on);

#endif
