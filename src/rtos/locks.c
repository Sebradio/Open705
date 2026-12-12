/* Locks the drivers ask for, under FreeRTOS. Without these (BOOT.BIN, one
 * task) the drivers' own weak versions do nothing. */
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "sublink.h"

/* The sub-CPU link (sublink.c): a recursive mutex, made at its first use.
 * Before the scheduler runs there is one thread, and nothing to lock. */
static SemaphoreHandle_t sublink_mutex;

void sublink_lock(void)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING)
        return;
    if (!sublink_mutex) {
        vTaskSuspendAll();              /* two tasks' first use at once: one makes it */
        if (!sublink_mutex)
            sublink_mutex = xSemaphoreCreateRecursiveMutex();
        xTaskResumeAll();
    }
    xSemaphoreTakeRecursive(sublink_mutex, portMAX_DELAY);
}

void sublink_unlock(void)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING || !sublink_mutex)
        return;
    xSemaphoreGiveRecursive(sublink_mutex);
}
