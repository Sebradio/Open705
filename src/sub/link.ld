/* Our sub-CPU program (STM32L051R8, IC901), beside Icom's loader.
 *
 * 0x08000000..0x08001FFF  Icom's loader: never written by us. Its reset
 *                         handler calls the application at 0x0800220C.
 * 0x08002000              our vector table (VTOR points here)
 * 0x0800220C              entry(): the loader's fixed call into the app
 * 0x0800FFF0..0x0800FFFF  the tail the loader reads: FFF4 its own version,
 *                         FFF8 the application's version string, FFFC a
 *                         pointer to "Icom Inc". FFFC == 0 (erased) keeps
 *                         the loader in its update mode, so it is written
 *                         last when flashing.
 * RAM 0x20000000..0x20001FFF (8 KiB). .data/.bss below 0x20001C00; the
 * word at 0x20001C00 asks entry() for the loader after a reset (the loader
 * clears only 0x20000000..0x20001BFF at start, and its stack, from
 * 0x20002000 down, stays far above it); our stack from 0x20002000 down.
 */
MEMORY
{
    VECT  (rx)  : ORIGIN = 0x08002000, LENGTH = 0x20C
    FLASH (rx)  : ORIGIN = 0x0800220C, LENGTH = 0x0800FFF0 - 0x0800220C
    TAIL  (r)   : ORIGIN = 0x0800FFF0, LENGTH = 16
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x1C00
}

ENTRY(entry)

SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > VECT

    .text : {
        KEEP(*(.entry))                 /* first: at 0x0800220C */
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
        _data_load = .;
    } > FLASH

    .data : AT(_data_load) {
        _data = .;
        LONG(0)                         /* never empty: ld ignores AT() on an empty section */
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM

    .bss (NOLOAD) : {
        _bss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    .tail : { KEEP(*(.tail)) } > TAIL

    _stack_top = 0x20002000;
    ASSERT(ADDR(.text) == 0x0800220C, "entry() must sit at 0x0800220C")
}
