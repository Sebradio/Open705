/* The FreeRTOS tick: OSTM0 in interval mode, configTICK_RATE_HZ interrupts
 * a second (interrupt 134, edge). OSTM0 counts the P0 clock, 32 MHz with
 * the 48 MHz crystal in clock mode 1 (as the stock loader leaves it). After
 * the hook its module clock is stopped; it is started here. */
#include "FreeRTOS.h"
#include "board.h"
#include "irq.h"

#define STBCR5      REG8(0xFCFE0428)
#define MSTP51      (1u << 1)           /* OSTM0 */

#define OSTM0       0xFCFEC000u
#define OSTM_CMP    REG32(OSTM0 + 0x00)
#define OSTM_TS     REG8(OSTM0 + 0x14)
#define OSTM_TT     REG8(OSTM0 + 0x18)
#define OSTM_CTL    REG8(OSTM0 + 0x20)
#define OSTM0_IRQ   134
#define OSTM_HZ     32000000u

extern void FreeRTOS_Tick_Handler(void);

/* configSETUP_TICK_INTERRUPT(), from vTaskStartScheduler() */
void vConfigureTickInterrupt(void)
{
    STBCR5 &= ~MSTP51;
    (void)STBCR5;                       /* in effect before the next access */
    OSTM_TT = 1;                        /* stopped */
    OSTM_CTL = 0x01;                    /* interval mode, interrupt at the start */
    OSTM_CMP = OSTM_HZ / configTICK_RATE_HZ - 1;
    irq_attach(OSTM0_IRQ, FreeRTOS_Tick_Handler, IRQ_PRIO_TICK, IRQ_EDGE);
    OSTM_TS = 1;
}
