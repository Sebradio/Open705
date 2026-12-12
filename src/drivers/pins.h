/* The ports of the RZ/A1H: their registers, and switching pins the way the
 * stock firmware does it. Port n, bit b is "Pn_b". */
#ifndef PINS_H
#define PINS_H

#include "board.h"

#define P(n)        REG16(0xFCFE3000 + 4 * (n))     /* output latch */
/* the latch's bits set or cleared in one write: bits 31..16 which, 15..0
 * to what (as the stock firmware writes BTRST: PSR4 = 08000800) */
#define PSR(n)      REG32(0xFCFE3100 + 4 * (n))
#define PPR(n)      REG16(0xFCFE3200 + 4 * (n))     /* pin levels, in any mode */
#define PM(n)       REG16(0xFCFE3300 + 4 * (n))     /* 1: input */
#define PMC(n)      REG16(0xFCFE3400 + 4 * (n))     /* 1: alternative function */
#define PFC(n)      REG16(0xFCFE3500 + 4 * (n))
#define PFCE(n)     REG16(0xFCFE3600 + 4 * (n))
#define PFCAE(n)    REG16(0xFCFE3A00 + 4 * (n))
#define PIBC(n)     REG16(0xFCFE7000 + 4 * (n))     /* 1: input buffer on */
#define PBDC(n)     REG16(0xFCFE7100 + 4 * (n))
#define PIPC(n)     REG16(0xFCFE7200 + 4 * (n))

/* A port's mode registers (PM, PMC, PFC, ...) have no set/clear form we
 * use, so changing some of their bits is read, change, write. Several
 * tasks set up pins of one port (port 4: the FPGA's P4_0..3 and the
 * Bluetooth module's BTPWS, BTRST), so with interrupts off around it: no
 * task switch between the read and the write. A few instructions. */
static inline uint32_t pins_irq_off(void)
{
    uint32_t cpsr = 0;

#ifdef __arm__                          /* not in the host tests (src/tests) */
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
#endif
    return cpsr;
}

static inline void pins_irq_restore(uint32_t cpsr)
{
#ifdef __arm__
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#else
    (void)cpsr;
#endif
}

/* Pins @mask of @port to alternative function @mode (1..8), in the stock
 * firmware's order: input buffer and bidirection off, the function, then
 * PIPC and PMC. */
static inline void pins_function(int port, uint16_t mask, int mode)
{
    int m = mode - 1;
    uint32_t c = pins_irq_off();

    PIBC(port) &= ~mask;
    PBDC(port) &= ~mask;
    PFC(port) = m & 1 ? PFC(port) | mask : PFC(port) & ~mask;
    PFCE(port) = m & 2 ? PFCE(port) | mask : PFCE(port) & ~mask;
    PFCAE(port) = m & 4 ? PFCAE(port) | mask : PFCAE(port) & ~mask;
    PIPC(port) |= mask;
    PMC(port) |= mask;
    pins_irq_restore(c);
}

static inline void pins_gpio(int port, uint16_t mask)
{
    uint32_t c = pins_irq_off();

    PMC(port) &= ~mask;
    PIPC(port) &= ~mask;
    pins_irq_restore(c);
}

/* GPIO outputs, latch first. The latch through PSR: only @mask changes,
 * so two tasks driving other pins of the same port do not undo it. */
static inline void pins_output(int port, uint16_t mask, int high)
{
    uint32_t c;

    PSR(port) = (uint32_t)mask << 16 | (high ? mask : 0);
    c = pins_irq_off();
    PM(port) &= ~mask;
    pins_irq_restore(c);
}

/* GPIO inputs: PPR reads them */
static inline void pins_input(int port, uint16_t mask)
{
    uint32_t c = pins_irq_off();

    PM(port) |= mask;
    PIBC(port) |= mask;
    pins_irq_restore(c);
}

#endif
