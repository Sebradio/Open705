/* The watchdog of FreeRTOS programs, and the way back to BOOT.BIN.
 *
 * The chip's own watchdog would reset it, and after a reset the hook starts
 * the stock firmware (it starts the card only after a press of POWER). So
 * the watchdog here is OSTM1, interrupting every 0.1 s at a priority that
 * FreeRTOS never masks: if the remote task has not fed it for
 * WATCHDOG_SECONDS, the program is taken as hung. Then, as after an abort or
 * a failed assert (hooks.c), rtos_recover() starts BOOT.BIN again from the
 * card, in remote mode, with why on its screen: a corrected APP.BIN can be
 * sent and started without touching the radio.
 *
 * Not caught: a hang with interrupts off. */
#include "board.h"
#include "irq.h"
#include "lib.h"
#include "mmu.h"
#include "remote.h"
#include "usb.h"
#include "watchdog.h"

#define STBCR5      REG8(0xFCFE0428)
#define MSTP50      (1u << 0)           /* OSTM1 */
#define OSTM0       0xFCFEC000u
#define OSTM1       0xFCFEC400u
#define OSTM_CMP(b) REG32((b) + 0x00)
#define OSTM_TS(b)  REG8((b) + 0x14)
#define OSTM_TT(b)  REG8((b) + 0x18)
#define OSTM_CTL(b) REG8((b) + 0x20)
#define OSTM1_IRQ   135
#define OSTM_HZ     32000000u

#define IRQ_PRIO_WATCHDOG 8             /* above configMAX_API_CALL_INTERRUPT_PRIORITY */

static volatile uint32_t fed;
static uint32_t seen, starving;

void watchdog_feed(void)
{
    fed++;
}

static void watchdog_tick(void)
{
    char why[48];

    if (fed != seen) {
        seen = fed;
        starving = 0;
    } else if (++starving >= WATCHDOG_SECONDS * 10) {
        format(why, sizeof why, "hung: no remote task for %u s", WATCHDOG_SECONDS);
        rtos_recover(why);
    }
}

void watchdog_start(void)
{
    STBCR5 &= ~MSTP50;
    (void)STBCR5;
    OSTM_TT(OSTM1) = 1;
    OSTM_CTL(OSTM1) = 0x00;             /* interval mode, no interrupt at the start */
    OSTM_CMP(OSTM1) = OSTM_HZ / 10 - 1;
    irq_attach(OSTM1_IRQ, watchdog_tick, IRQ_PRIO_WATCHDOG, IRQ_EDGE);
    OSTM_TS(OSTM1) = 1;
}

void watchdog_stop(void)
{
    OSTM_TT(OSTM1) = 1;
}

/* start.S: rtos_recover() switches to SVC mode, interrupts off, on a fresh
 * stack, and comes here. Nothing of FreeRTOS is used any more. */
void __attribute__((noreturn)) recover_main(const char *why)
{
    char text[REMOTE_WHY_SIZE];
    uint32_t n = 0;

    while (n < sizeof text - 1 && why[n]) { /* @why may be on the old stack */
        text[n] = why[n];
        n++;
    }
    text[n] = 0;
    OSTM_TT(OSTM0) = 1;                 /* the tick and the watchdog stopped */
    OSTM_TT(OSTM1) = 1;
    irq_stop();
    transfer_cancel();
    say("\nAPP.BIN stopped: %s\n", text);
    start_boot(text);                   /* from the card; returns if it cannot */

    /* the card failed us: BOOT.BIN as it still is in RAM */
    for (n = 0; n < REMOTE_WHY_SIZE; n++)
        REMOTE_WHY[n] = text[n];
    REMOTE_STAY = REMOTE_STAY_MAGIC;
    usb_stop();
    mmu_off();                          /* the hand-over state; I-cache emptied */
    ((void (*)(void))RAM_BOOT)();
    for (;;)
        ;
}
