/* APP.BIN: everything in RAM from 0x20100000, the exception vectors first
 * (src/rtos/start.S): they are the entry point, and VBAR wants them 32-byte
 * aligned. */
ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0x20100000, LENGTH = 6M }
SECTIONS {
    __image_start = ORIGIN(RAM);
    .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(4); } > RAM
    .data : { *(.data*) . = ALIGN(4); } > RAM
    .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > RAM
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) }
}
