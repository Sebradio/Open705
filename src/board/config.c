/* The board's table (api.h), from the words in its board.h. */
#include "board.h"
#include "api.h"

const struct board_config board_config = {
    .name = BOARD_NAME, .card_folder = BOARD_CARD_FOLDER,
    .present = BOARD_PRESENT, .implemented = BOARD_IMPLEMENTED,
    .width = LCD_W, .height = LCD_H,
    .ram_start = 0x20000000, .ram_end = RAM_TOP,
    .boot_load = BOARD_BOOT_LOAD, .app_load = BOARD_APP_LOAD,
};

const char *board_feature_status(enum board_feature feature)
{
    return feature && (board_config.implemented & feature) == (uint32_t)feature ?
        "available" : BOARD_UNAVAILABLE_MESSAGE;
}
