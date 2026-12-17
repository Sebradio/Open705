/* board/config.c: the IC-705's table agrees with the memory map and the
 * load addresses the images are linked for (board/ic705/build.mk). */
#include "host.h"
#include "../board/config.c"

int main(void)
{
    CHECK_STR(board_config.name, "ic705");
    CHECK_STR(board_config.card_folder, "IC-705");
    CHECK_EQ(board_config.width, 480);
    CHECK_EQ(board_config.height, 272);

    /* the hook's limits (board.h): BOOT.BIN and APP.BIN inside the RAM, and
     * where make links them */
    CHECK_EQ(board_config.ram_start, 0x20000000);
    CHECK_EQ(board_config.ram_end, 0x20a00000);
    CHECK_EQ(board_config.boot_load, 0x20700000);
    CHECK_EQ(board_config.app_load, 0x20100000);
    CHECK(board_config.app_load >= APP_MIN && board_config.app_load < APP_MAX);
    CHECK(board_config.boot_load >= APP_MAX && board_config.boot_load < BOOT_MAX);

    /* what the radio has, and what of it is driven: everything but the C5517 */
    for (unsigned f = BOARD_DISPLAY; f <= BOARD_MODES; f <<= 1)
        CHECK(board_config.present & f);
    CHECK_EQ(board_config.implemented, board_config.present & ~(uint32_t)BOARD_C5517);
    CHECK_STR(board_feature_status(BOARD_SHARC), "available");
    CHECK_STR(board_feature_status(BOARD_WIFI), "available");
    CHECK_STR(board_feature_status(BOARD_C5517), "not on IC-705 yet");
    /* two features at once only when both are driven; none is no feature */
    CHECK_STR(board_feature_status(BOARD_SHARC | BOARD_GPS), "available");
    CHECK_STR(board_feature_status(BOARD_SHARC | BOARD_C5517), "not on IC-705 yet");
    CHECK_STR(board_feature_status(0), "not on IC-705 yet");
    return check_done("test_board");
}
