/* The MMU and the L1 caches of the Cortex-A9.
 *
 * A flat map in 1 MB sections (virtual = physical):
 *
 *   0x20000000 - 0x207FFFFF, 0x20900000 - 0x209FFFFF   RAM: normal, write-back,
 *                                                     write-allocate
 *   0x20800000 - 0x208FFFFF   the frame buffer and the receive area: normal,
 *                             not cached (VDC5 reads the frame buffer itself)
 *   everything else           strongly ordered, never executed: registers
 *                             behave as with the MMU off
 *   MMU_PORTS_FAST            a second view of 0xFCF00000 (the I/O ports
 *                             among them), as Device memory: a write goes
 *                             into the write buffer and the CPU goes on, in
 *                             order with the other writes there, instead
 *                             of waiting for the bus to take it. Only the
 *                             FPGA's bit-banged configuration uses it
 *                             (drivers/dsp.c)
 *
 * The L2 cache (PL310) stays off. BOOT.BIN runs with all of this off, and a
 * program hands over to it in that state (mmu_off() in remote/restart.c). */
#include "board.h"
#include "mmu.h"

#define SECTION        0x2u
#define AP_FULL        (3u << 10)
#define XN             (1u << 4)
#define NORMAL_WBWA    (1u << 12 | 1u << 3 | 1u << 2)  /* TEX 001, C, B */
#define NORMAL_NC      (1u << 12)                       /* TEX 001 */
#define STRONGLY_ORD   0u
#define DEVICE_SHARED  (1u << 2)                         /* TEX 000, B */
#define PORTS_PHYS     0xFCF00000u

#define SCTLR_M        (1u << 0)
#define SCTLR_A        (1u << 1)
#define SCTLR_C        (1u << 2)
#define SCTLR_Z        (1u << 11)
#define SCTLR_I        (1u << 12)

static uint32_t table[4096] __attribute__((aligned(16384)));

static uint32_t sctlr(void)
{
    uint32_t v;

    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
    return v;
}

static void set_sctlr(uint32_t v)
{
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0\n\tisb" :: "r"(v) : "memory");
}

/* every line of the L1 data cache, by set and way: @op 0 invalidate,
 * 1 clean and invalidate */
static void dcache_all(int op)
{
    uint32_t ccsidr, sets, ways, line_shift, way_shift;

    __asm__ volatile("mcr p15, 2, %0, c0, c0, 0\n\tisb" :: "r"(0));   /* CSSELR: L1 data */
    __asm__ volatile("mrc p15, 1, %0, c0, c0, 0" : "=r"(ccsidr));
    line_shift = (ccsidr & 7) + 4;
    ways = (ccsidr >> 3 & 0x3FF) + 1;
    sets = (ccsidr >> 13 & 0x7FFF) + 1;
    way_shift = __builtin_clz(ways - 1);
    for (uint32_t w = 0; w < ways; w++)
        for (uint32_t s = 0; s < sets; s++) {
            uint32_t v = w << way_shift | s << line_shift;

            if (op)
                __asm__ volatile("mcr p15, 0, %0, c7, c14, 2" :: "r"(v));  /* DCCISW */
            else
                __asm__ volatile("mcr p15, 0, %0, c7, c6, 2" :: "r"(v));   /* DCISW */
        }
    __asm__ volatile("dsb" ::: "memory");
}

static void icache_and_predictor_invalidate(void)
{
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0\n\t"   /* ICIALLU */
                     "mcr p15, 0, %0, c7, c5, 6\n\t"   /* BPIALL */
                     "dsb\n\tisb" :: "r"(0) : "memory");
}

void mmu_on(void)
{
    for (uint32_t i = 0; i < 4096; i++) {
        uint32_t base = i << 20, attr;

        if (base >= 0x20000000u && base < RAM_TOP)
            attr = base == (RAM_FB & ~0xFFFFFu) ? NORMAL_NC : NORMAL_WBWA;
        else
            attr = STRONGLY_ORD | XN;
        table[i] = base | attr | AP_FULL | SECTION;
    }
    table[MMU_PORTS_FAST >> 20] = PORTS_PHYS | DEVICE_SHARED | XN | AP_FULL | SECTION;

    dcache_all(0);                      /* whatever the caches hold from before */
    icache_and_predictor_invalidate();
    __asm__ volatile("mcr p15, 0, %0, c8, c7, 0" :: "r"(0));             /* TLBIALL */
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 2" :: "r"(0));             /* TTBCR: TTBR0 only */
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" :: "r"((uint32_t)table | 0x4A));  /* walks WBWA */
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" :: "r"(1));             /* domain 0: client */
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    set_sctlr((sctlr() & ~SCTLR_A) | SCTLR_M | SCTLR_C | SCTLR_I | SCTLR_Z);
}

/* mmu_off() is in mmu_off.S */

void cache_code_written(void)
{
    if (sctlr() & SCTLR_C)
        dcache_all(1);
    icache_and_predictor_invalidate();
}

int mmu_enabled(void)
{
    return sctlr() & SCTLR_M ? 1 : 0;
}
