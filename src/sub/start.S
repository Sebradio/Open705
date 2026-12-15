/* Start of our sub-CPU program: the vector table and entry().
 *
 * Icom's loader runs first after every reset. If the word at 0x0800FFFC
 * is set it calls 0x0800220C, which is entry() below; the loader's stack
 * and clock settings are still in place.
 *
 * entry() first decides whether to hand the chip back to the loader's
 * update mode, before it touches anything else. That is the way back when
 * a program of ours misbehaves, so it is kept small and in assembly:
 *  - a word in RAM asks for it (set by sub_to_loader() before a reset, for
 *    the ARM's "fb a2 a2"), or
 *  - the ARM holds SCTXS (our PB6, ARM P4_9) high and SCTRG (our PC13,
 *    ARM P7_11) low through the reset and for about 1 ms after it. The ARM
 *    never does that in normal use: SCTXS is high only while transmitting,
 *    and SCTRG is low only for one frame.
 * The update mode is then entered exactly as the loader enters it when no
 * program is in flash (its code at 0x080008B4): clear its RAM, set the
 * pins, set up the link, wait for the ARM.
 */
    .syntax unified
    .cpu cortex-m0plus
    .thumb

    .equ RCC_IOPENR,   0x4002102C
    .equ GPIOB_MODER,  0x50000400
    .equ GPIOB_IDR,    0x50000410
    .equ GPIOC_MODER,  0x50000800
    .equ GPIOC_IDR,    0x50000810
    .equ SCB_VTOR,     0xE000ED08
    .equ LOADER_WORD,  0x20001C00     /* outside .data/.bss, see link.ld */
    .equ LOADER_MAGIC, 0x4C4F4144     /* "LOAD" */
    .equ ESCAPE_LOOPS, 4000           /* about 1 ms at 32 MHz, longer when slower */

/* ---------------------------------------------------------- vector table */
    .section .vectors, "a"
    .align 2
    .global vectors
vectors:
    .word _stack_top
    .word entry
    .word fault_handler             /* NMI */
    .word fault_handler             /* HardFault */
    .rept 7
    .word 0
    .endr
    .word default_handler           /* SVCall */
    .word 0, 0
    .word default_handler           /* PendSV */
    .word systick_handler
    .rept 32                        /* IRQ 0..31 */
    .word default_handler
    .endr

/* ---------------------------------------------------------------- entry */
    .section .entry, "ax"
    .global entry
    .thumb_func
entry:
    cpsid i
    ldr r0, =_stack_top
    msr msp, r0

    /* asked for by the program before a reset? */
    ldr r1, =LOADER_WORD
    ldr r0, [r1]
    ldr r2, =LOADER_MAGIC
    cmp r0, r2
    bne 1f
    movs r0, #0
    str r0, [r1]
    b to_loader

    /* the ARM's escape: PB6 high, PC13 low, all the time */
1:  ldr r1, =RCC_IOPENR
    ldr r0, [r1]
    movs r2, #6                     /* IOPBEN | IOPCEN */
    orrs r0, r2
    str r0, [r1]
    ldr r1, =GPIOB_MODER            /* PB6 input: bits 13:12 = 00 */
    ldr r0, [r1]
    ldr r2, =(3 << 12)
    bics r0, r2
    str r0, [r1]
    ldr r1, =GPIOC_MODER            /* PC13 input: bits 27:26 = 00 */
    ldr r0, [r1]
    ldr r2, =(3 << 26)
    bics r0, r2
    str r0, [r1]

    ldr r3, =ESCAPE_LOOPS
    ldr r4, =GPIOB_IDR
    ldr r5, =GPIOC_IDR
2:  ldr r0, [r4]
    lsls r0, r0, #(31 - 6)          /* PB6 into the sign bit */
    bpl start_program               /* low: no escape */
    ldr r0, [r5]
    lsls r0, r0, #(31 - 13)         /* PC13 into the sign bit */
    bmi start_program               /* high: no escape */
    subs r3, r3, #1
    bne 2b

    .global to_loader
    .thumb_func
to_loader:
    /* the loader's own path into its update mode (0x080008B4 .. 0x080008CA) */
    ldr r0, =0x20002000             /* its stack, from its vector table */
    msr msp, r0
    ldr r0, =0x08000845             /* clear its RAM, 0x20000000..0x20001BFF */
    blx r0
    ldr r0, =0x080008F1             /* its pins */
    blx r0
    ldr r0, =0x08000A59             /* its link */
    blx r0
    ldr r0, =0x080007BD             /* wait for the ARM; does not return */
    blx r0
3:  b 3b

start_program:
    ldr r1, =SCB_VTOR
    ldr r0, =vectors
    str r0, [r1]
    /* .data from flash, .bss cleared */
    ldr r0, =_data
    ldr r1, =_edata
    ldr r2, =_data_load
4:  cmp r0, r1
    bhs 5f
    ldr r3, [r2]
    str r3, [r0]
    adds r0, r0, #4
    adds r2, r2, #4
    b 4b
5:  ldr r0, =_bss
    ldr r1, =_ebss
    movs r2, #0
6:  cmp r0, r1
    bhs 7f
    str r2, [r0]
    adds r0, r0, #4
    b 6b
7:  bl main
8:  b 8b

    .pool

/* ------------------------------------------------------------- faults */
    .text
    .global fault_handler
    .thumb_func
fault_handler:                      /* start again; the escape still works */
    ldr r0, =0xE000ED0C             /* AIRCR */
    ldr r1, =0x05FA0004             /* VECTKEY | SYSRESETREQ */
    dsb
    str r1, [r0]
    dsb
9:  b 9b

    .weak default_handler
    .thumb_func
default_handler:
    b fault_handler

    .weak systick_handler
    .thumb_func
systick_handler:
    bx lr

    .pool
