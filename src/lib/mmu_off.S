/* mmu_off(): back to the hand-over state (mmu.h). In assembly because no
 * memory may be touched between switching the data cache off and writing
 * its dirty lines back: a store then would go to RAM, and the older dirty
 * line written back after it would overwrite it. Registers only. */
    .syntax unified
    .arm
    .text
    .global mmu_off
    .type mmu_off, %function
mmu_off:
    mrc p15, 0, r0, c1, c0, 0       @ SCTLR
    tst r0, #0x5                    @ M or C
    tsteq r0, #0x1000               @ or I
    bxeq lr                         @ all off: BOOT.BIN, nothing to do
    push {r4, lr}                   @ before C goes off: written back below
    bic r1, r0, #0x4                @ C off: no new lines
    mcr p15, 0, r1, c1, c0, 0
    isb

    mov r1, #0
    mcr p15, 2, r1, c0, c0, 0       @ CSSELR: L1 data
    isb
    mrc p15, 1, r1, c0, c0, 0       @ CCSIDR
    and r2, r1, #7
    add r2, r2, #4                  @ r2: log2(line size)
    ubfx r3, r1, #3, #10            @ r3: ways - 1
    ubfx r12, r1, #13, #15          @ r12: sets - 1
    clz r1, r3                      @ r1: way shift
1:  mov r0, r12                     @ each way ...
2:  lsl r4, r3, r1                  @ ... each set: clean and invalidate
    orr r4, r4, r0, lsl r2
    mcr p15, 0, r4, c7, c14, 2      @ DCCISW
    subs r0, r0, #1
    bge 2b
    subs r3, r3, #1
    bge 1b
    dsb

    mrc p15, 0, r0, c1, c0, 0
    bic r0, r0, #0x5                @ M, C
    bic r0, r0, #0x1800             @ Z, I
    mcr p15, 0, r0, c1, c0, 0
    isb
    mov r0, #0
    mcr p15, 0, r0, c7, c5, 0       @ ICIALLU
    mcr p15, 0, r0, c7, c5, 6       @ BPIALL
    mcr p15, 0, r0, c8, c7, 0       @ TLBIALL
    dsb
    isb
    pop {r4, pc}
    .size mmu_off, . - mmu_off
