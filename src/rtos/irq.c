/* The GIC (PL390 at 0xE8201000, 32 priority levels) and the handler table.
 * The FreeRTOS port's IRQ entry (portASM.S) acknowledges the interrupt,
 * switches to the SVC stack and calls vApplicationIRQHandler() with the
 * ID; it writes the end of interrupt itself. */
#include "board.h"
#include "irq.h"

#define GICD          0xE8201000u
#define GICD_CTLR     REG32(GICD + 0x000)
#define GICD_ISENABLER(n) REG32(GICD + 0x100 + 4 * (n))
#define GICD_ICENABLER(n) REG32(GICD + 0x180 + 4 * (n))
#define GICD_ICPENDR(n)   REG32(GICD + 0x280 + 4 * (n))
#define GICD_IPRIORITYR(id) REG8(GICD + 0x400 + (id))
#define GICD_ITARGETSR(id)  REG8(GICD + 0x800 + (id))
#define GICD_ICFGR(n)     REG32(GICD + 0xC00 + 4 * (n))

#define GICC          0xE8202000u
#define GICC_CTLR     REG32(GICC + 0x00)
#define GICC_PMR      REG32(GICC + 0x04)
#define GICC_BPR      REG32(GICC + 0x08)

#define GICD_ISACTIVER(n) REG32(GICD + 0x300 + 4 * (n))
#define GICC_EOIR     REG32(GICC + 0x10)

static void (*handlers[IRQ_COUNT])(void);
static uint32_t unexpected;             /* interrupts without a handler */

/* interrupts left active by a handler that never returned (rtos_recover()
 * from one) ended, or the GIC would hold back everything of lower priority */
static void end_active(void)
{
    for (unsigned n = 0; n < (IRQ_COUNT + 31) / 32; n++)
        for (unsigned b = 0; b < 32; b++)
            if (GICD_ISACTIVER(n) & 1u << b)
                GICC_EOIR = 32 * n + b;
}

void irq_stop(void)
{
    GICD_CTLR = 0;
    for (unsigned n = 0; n < (IRQ_COUNT + 31) / 32; n++) {
        GICD_ICENABLER(n) = ~0u;
        GICD_ICPENDR(n) = ~0u;
    }
    end_active();
}

void irq_init(void)
{
    end_active();
    GICD_CTLR = 0;
    for (unsigned n = 0; n < (IRQ_COUNT + 31) / 32; n++) {
        GICD_ICENABLER(n) = ~0u;
        GICD_ICPENDR(n) = ~0u;
    }
    GICC_PMR = 0xFF;                    /* nothing masked by priority */
    GICC_BPR = 0;                       /* all priority bits pre-empt */
    GICD_CTLR = 1;
    GICC_CTLR = 1;
}

void irq_attach(unsigned id, void (*fn)(void), unsigned prio, enum irq_trigger trigger)
{
    uint32_t cfg;

    if (id >= IRQ_COUNT)
        return;
    handlers[id] = fn;
    GICD_IPRIORITYR(id) = (prio & 31) << 3;
    GICD_ITARGETSR(id) = 1;
    cfg = GICD_ICFGR(id / 16) & ~(3u << (2 * (id % 16)));
    GICD_ICFGR(id / 16) = cfg | (trigger == IRQ_EDGE ? 2u : 0u) << (2 * (id % 16));
    GICD_ISENABLER(id / 32) = 1u << (id % 32);
}

void irq_enable(unsigned id, int on)
{
    if (id >= IRQ_COUNT)
        return;
    if (on)
        GICD_ISENABLER(id / 32) = 1u << (id % 32);
    else
        GICD_ICENABLER(id / 32) = 1u << (id % 32);
}

void irq_detach(unsigned id)
{
    if (id >= IRQ_COUNT)
        return;
    GICD_ICENABLER(id / 32) = 1u << (id % 32);
    handlers[id] = 0;
}

/* called by the port with the acknowledged ID */
void vApplicationIRQHandler(uint32_t iar)
{
    unsigned id = iar & 0x3FF;

    if (id < IRQ_COUNT && handlers[id])
        handlers[id]();
    else
        unexpected++;
}
