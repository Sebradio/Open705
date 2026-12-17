/* The IC-705's main CPU (RZ/A1H at 384 MHz) as the programs on the card see
 * it: the clock they keep time with, the memory map, the LCD's size. */
#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>
#include "../rza1.h"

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

/* The board as board/config.c describes it (board/api.h). Only words here:
 * nothing of it is linked into the 705's BOOT.BIN or APP.BIN, which stay
 * byte for byte what they were before the boards were split. */
#define BOARD_NAME          "ic705"
#define BOARD_CARD_FOLDER   "IC-705"
#define BOARD_PRESENT       (BOARD_DISPLAY | BOARD_INPUT | BOARD_CONSOLE | BOARD_SD | \
                             BOARD_SHARC | BOARD_FPGA | BOARD_C5517 | BOARD_SUBCPU | \
                             BOARD_WIFI | BOARD_BLUETOOTH | BOARD_GPS | BOARD_BATTERY | \
                             BOARD_AUDIO | BOARD_RF | BOARD_MODES)
/* the IF processing and the vocoders are on the SHARC and the ARM; the
 * radio's own C5517 is not driven */
#define BOARD_IMPLEMENTED   (BOARD_PRESENT & ~BOARD_C5517)
#define BOARD_BOOT_LOAD     RAM_BOOT
#define BOARD_APP_LOAD      0x20100000UL
#define BOARD_UNAVAILABLE_MESSAGE "not on IC-705 yet"

#endif
