/* \IC-705 on the SD card, and the programs in it. */
#include "board.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "remote.h"
#include "sd.h"

uint32_t ic705_dir;
char card_info[40] = "not read";
int card_result = 1;

int card_open(void)
{
    uint32_t size;
    int r;

    ic705_dir = 0;
    if ((r = sd_init()) || (r = fat_mount()) ||
        (r = fat_find_in(0, "IC-705", 1, &ic705_dir, &size))) {
        ic705_dir = 0;
        card_result = r;
        format(card_info, sizeof card_info, "%s", error_name(r));
        return r;
    }
    card_result = 0;
    format(card_info, sizeof card_info, "%s, %s", sd_is_sdhc() ? "SDHC" : "SD", fat_type());
    return 0;
}

const char *check_header(const uint8_t *file, uint32_t size, uint32_t limit)
{
    const struct header *h = (const struct header *)file;

    if (size < 512 + 4)
        return "too short";
    for (int i = 0; i < 8; i++)
        if (h->magic[i] != "IC705SDB"[i])
            return "no IC705SDB header (mkboot.py)";
    if (h->version != 1 || crc32(file, 28) != h->header_crc)
        return "header damaged";
    if (h->size != size - 512)
        return "size differs from the header";
    if (h->load & 511 || h->load < APP_MIN || h->load > limit || h->size > limit - h->load ||
        h->entry < h->load || h->entry >= h->load + h->size || h->entry & 3)
        return "load address out of range";
    if (crc32(file + 512, h->size) != h->image_crc)
        return "image CRC wrong";
    return 0;
}

const struct header *load_file(const char *name, uint8_t *dest, uint32_t room, uint32_t limit)
{
    uint32_t cluster, size;
    const char *why;
    int r;

    if (!ic705_dir && card_open()) {
        fail("card: %s", card_info);
        return 0;
    }
    if ((r = fat_find_in(ic705_dir, name, 0, &cluster, &size)) ||
        (r = fat_load(cluster, size, dest, room))) {
        fail("%s: %s", name, error_name(r));
        return 0;
    }
    if ((why = check_header(dest, size, limit))) {
        fail("%s: %s", name, why);
        return 0;
    }
    return (const struct header *)dest;
}
