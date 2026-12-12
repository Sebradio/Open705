/* Copied to RAM_TRAMP and run from there: copy r2 words from r0 to r1, then
 * jump to r3. restart.c uses it to start a new BOOT.BIN over whatever runs
 * where it goes. */
    .syntax unified
    .arm
    .text
    .global tramp_start, tramp_end
tramp_start:
1:  ldr ip, [r0], #4
    str ip, [r1], #4
    subs r2, r2, #1
    bne 1b
    dsb
    isb
    bx  r3
tramp_end:
