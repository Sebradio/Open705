/* The default layout, ui/layout/main.jsonc, in APP.BIN as ui_layout_default[]:
 * the file's bytes and a NUL. (The Makefile rebuilds this when it changes.) */
    .section .rodata.ui_layout_default, "a"
    .global ui_layout_default
ui_layout_default:
    .incbin "ui/layout/main.jsonc"
    .byte 0
