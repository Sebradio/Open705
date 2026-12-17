/* What a board is: what the radio has and what of it this firmware drives.
 * Each board says so in its board/NAME/board.h; board/config.c turns that
 * into one table, for code shared by several radios that has to ask ("is
 * there Wi-Fi here?") instead of knowing. Having a part and driving it are
 * two things: a radio can have a C5517 that nothing here talks to yet.
 * Nothing that tunes, transmits or loads an FPGA belongs here. */
#ifndef BOARD_API_H
#define BOARD_API_H

#include <stdint.h>

enum board_feature {
    BOARD_DISPLAY   = 1u << 0,  BOARD_INPUT     = 1u << 1,
    BOARD_CONSOLE   = 1u << 2,  BOARD_SD        = 1u << 3,
    BOARD_SHARC     = 1u << 4,  BOARD_FPGA      = 1u << 5,
    BOARD_C5517     = 1u << 6,  BOARD_SUBCPU    = 1u << 7,
    BOARD_WIFI      = 1u << 8,  BOARD_BLUETOOTH = 1u << 9,
    BOARD_GPS       = 1u << 10, BOARD_BATTERY   = 1u << 11,
    BOARD_AUDIO     = 1u << 12, BOARD_RF        = 1u << 13,
    BOARD_MODES     = 1u << 14,
};

struct board_config {
    const char *name;           /* "ic705" */
    const char *card_folder;    /* the folder on the card: "IC-705" */
    uint32_t present;           /* board_feature bits the radio has */
    uint32_t implemented;       /* ... and the firmware drives */
    unsigned width, height;     /* the LCD */
    uint32_t ram_start, ram_end, boot_load, app_load;
};
extern const struct board_config board_config;

/* "available", or the board's words for a feature it does not drive */
const char *board_feature_status(enum board_feature feature);

#endif
