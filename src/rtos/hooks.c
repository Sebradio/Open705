/* When something goes wrong under FreeRTOS: a failed configASSERT, a stack
 * overflow, the heap full, an abort or an undefined instruction (start.S).
 * Everything stops and BOOT.BIN starts again in remote mode, with what and
 * where on its screen (watchdog.c), so a corrected APP.BIN can be sent. */
#include "FreeRTOS.h"
#include "task.h"
#include "lib.h"
#include "watchdog.h"

static char why[64];

void vAssertCalled(const char *file, int line)
{
    const char *name = file;

    for (const char *p = file; *p; p++)  /* the file's name, without its path */
        if (*p == '/')
            name = p + 1;
    format(why, sizeof why, "assert failed: %s line %d", name, line);
    rtos_recover(why);
}

void vApplicationMallocFailedHook(void)
{
    rtos_recover("FreeRTOS heap full");
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    format(why, sizeof why, "stack overflow in task %s", name);
    rtos_recover(why);
}

/* start.S: @kind 1 undefined instruction, 3 prefetch abort, 4 data abort;
 * @lr the interrupted code's, and the task that ran */
void rtos_fault(uint32_t kind, uint32_t pc, uint32_t lr)
{
    static const char *const names[] = {
        "exception", "undefined instruction", "exception", "prefetch abort", "data abort",
    };
    const char *task = xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED ? "-" : pcTaskGetName(0);

    format(why, sizeof why, "%s at %08lx, lr %08lx, %s", names[kind < 5 ? kind : 0], pc, lr, task);
    rtos_recover(why);
}
