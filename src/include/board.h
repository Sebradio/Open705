/* The IC-705's main CPU (RZ/A1H at 384 MHz) as the programs on the card see
 * it: the clock they keep time with, the memory map, the LCD's size. */
#ifndef BOARD_H
#define BOARD_H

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

/* Memory: 10 MB of on-chip RAM, nothing else.
 *
 *   0x20000000 - 0x200101FF   the stock loader and the hook (hook)
 *   0x20010200 - 0x206FFFFF   APP.BIN (linked at 0x20100000), code sent with "load"
 *   0x20700000 - 0x207FFFFF   BOOT.BIN
 *   0x20800000 - 0x2083FBFF   the LCD frame buffer, 480 x 272 RGB565
 *   0x20840000 - 0x209BFFFF   BOOT.BIN: files as they arrive
 *   0x209C0000 - 0x209C01FF   BOOT.BIN: the copy loop that starts a new one
 *   0x209C8000 - 0x209D003F   the log (lib/log.c), kept from program to program
 *   0x209F0000 - 0x209FFFFF   the stack, from the top down
 *
 * The hook loads BOOT.BIN anywhere from 0x20010200 to 0x207FFFFF. */
#define RAM_LOW     0x20010200UL
#define RAM_BOOT    0x20700000UL
#define RAM_FB      0x20800000UL
#define RAM_STAGE   0x20840000UL
#define RAM_TRAMP   0x209C0000UL
#define RAM_LOG     0x209C8000UL        /* a 64-byte header, then LOG_SIZE bytes */
#define LOG_SIZE    32768u
#define RAM_STACK   0x209F0000UL
#define RAM_TOP     0x20A00000UL

/* where programs may be loaded (the hook's limits) */
#define APP_MIN     RAM_LOW
#define APP_MAX     RAM_BOOT
#define BOOT_MAX    RAM_FB
#define STAGE       ((uint8_t *)RAM_STAGE)
#define STAGE_MAX   (RAM_TRAMP - RAM_STAGE)

#define LCD_W 480
#define LCD_H 272
#define FB ((volatile uint16_t *)RAM_FB)

#endif
