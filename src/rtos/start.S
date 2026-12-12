/* Entry of a FreeRTOS program for the card (APP.BIN): the first byte after
 * the header, at its load address. BOOT.BIN jumps here in SVC mode, ARM
 * state, interrupts off, the MMU and caches off.
 *
 * The exception vectors are the first thing in the image (link.ld), so the
 * entry point is vector 0. VBAR points at them; SWI and IRQ go to the
 * FreeRTOS port (portASM.S), the others to rtos_fault() (hooks.c).
 *
 * Stacks, at the top of RAM (include/board.h: 0x209F0000 - 0x209FFFFF):
 *   SVC        0x20A00000   main(), then the port's nested interrupts
 *   IRQ        0x209F4000   the port's IRQ entry, a few words
 *   abort/und  0x209F2000   rtos_fault() */
    .syntax unified
    .arm

    .section .vectors, "ax"
    .global _start
    .align 5
vectors:
_start:
    b   reset
    b   undefined
    ldr pc, =FreeRTOS_SWI_Handler
    b   prefetch_abort
    b   data_abort
    b   .
    ldr pc, =FreeRTOS_IRQ_Handler
    b   .                           @ FIQ unused

reset:
    ldr r0, =vectors
    mcr p15, 0, r0, c12, c0, 0      @ VBAR
    isb

    cps #0x12                       @ IRQ
    ldr sp, =0x209F4000
    cps #0x17                       @ abort
    ldr sp, =0x209F2000
    cps #0x1B                       @ undefined
    ldr sp, =0x209F2000
    cps #0x13                       @ back to SVC
    ldr sp, =0x20A00000

    ldr r1, =__bss_start            @ .bss: clear
    ldr r2, =__bss_end
    mov r3, #0
1:  cmp r1, r2
    strlo r3, [r1], #4
    blo 1b

    /* the VFP/NEON unit on (the vocoders, vocoder/: float): CP10 and CP11
     * open in CPACR, then FPEXC.EN. A task that uses it first calls
     * portTASK_USES_FLOATING_POINT(), for the port to keep its registers */
    mrc p15, 0, r0, c1, c0, 2       @ CPACR
    orr r0, r0, #0xF << 20
    mcr p15, 0, r0, c1, c0, 2
    isb
    mov r0, #0x40000000             @ FPEXC.EN
    vmsr fpexc, r0

    bl  mmu_on                      @ lib/mmu.c: caches on; the table is in .bss
    bl  main
2:  wfi
    b   2b

/* rtos_recover(why): from any mode, whatever the stack; SVC mode, interrupts
 * off, the top of the SVC stack, then recover_main(why) (watchdog.c) */
    .global rtos_recover
rtos_recover:
    cpsid if
    cps #0x13
    ldr sp, =0x20A00000
    b   recover_main

/* r0: what happened, r1: where (the return address the exception left),
 * r2: the interrupted code's lr (the tasks run in System mode, whose lr
 * this is): who called, when a bad pointer was jumped to */
undefined:
    mov r0, #1
    sub r1, lr, #4
    cps #0x1F
    mov r2, lr
    cps #0x1B
    b   rtos_fault
prefetch_abort:
    mov r0, #3
    sub r1, lr, #4
    cps #0x1F
    mov r2, lr
    cps #0x17
    b   rtos_fault
data_abort:
    mov r0, #4
    sub r1, lr, #8
    cps #0x1F
    mov r2, lr
    cps #0x17
    b   rtos_fault
    .ltorg
