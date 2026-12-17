/* What every board with an RZ/A1H shares: the clock the programs keep time
 * with. A board's board.h includes it; the rest of board.h (memory map, LCD)
 * is the board's own. */
#ifndef BOARD_RZA1_H
#define BOARD_RZA1_H

#include <stdint.h>
#include "regs.h"

/* Time: the CPU's cycle counter, counting every 64 cycles (PMCR.D), 6 MHz
 * on the radio. It needs no peripheral and no module clock. QEMU's counts at
 * 1 GHz, so in the emulator every time is about 2.6 times shorter. */
#define TICKS_PER_MS  6000u
#define TICKS_PER_SEC (1000 * TICKS_PER_MS)

#ifdef __arm__
static inline void ticks_start(void)
{
    uint32_t pmcr;

    __asm__ volatile("mrc p15, 0, %0, c9, c12, 0" : "=r"(pmcr));
    pmcr |= 1u << 0 | 1u << 3;          /* E: enable, D: count every 64 cycles */
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 0" :: "r"(pmcr));
    __asm__ volatile("mcr p15, 0, %0, c9, c12, 1" :: "r"(1u << 31));   /* the cycle counter on */
    __asm__ volatile("isb");
}

static inline uint32_t ticks(void)
{
    uint32_t v;

    __asm__ volatile("mrc p15, 0, %0, c9, c13, 0" : "=r"(v));
    return v;
}

/* Busy for @ms; ends after a bounded number of rounds even if the cycle
 * counter were not running */
static inline void delay_ms(uint32_t ms)
{
    uint32_t t0 = ticks();

    for (uint32_t n = 0; ticks() - t0 < ms * TICKS_PER_MS && n < ms * 100000u; n++)
        __asm__ volatile("" ::: "memory");
}
#endif                                  /* the host tests: host.h (regs.h) */

#endif
