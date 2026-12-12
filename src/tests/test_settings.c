/* settings.c with fat.c on a FAT16 card image in RAM */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include "host.h"
#include "../fs/fat.c"
#include "../rtos/settings.c"

static uint8_t image[16 << 20];         /* mkfs.vfat writes it, 16 MB */
static uint8_t file[512] __attribute__((aligned(4)));
static uint8_t zeros[64 * 512] __attribute__((aligned(4)));

static void make_card(void)
{
    uint32_t cluster, size;
    FILE *fp;

    if (system("rm -f set.img; mkfs.vfat -C -F 16 set.img 16384 >/dev/null") ||
        !(fp = fopen("set.img", "rb"))) {
        CHECK(!"mkfs.vfat made an image");
        exit(1);
    }
    CHECK_EQ(fread(image, 1, sizeof image, fp), sizeof image);
    fclose(fp);
    host_card(image, sizeof image);
    CHECK_EQ(fat_mount(), 0);

    /* \IC-705: a cluster of zeros made a directory (fat.c makes none) */
    CHECK(v.spc * 512 <= sizeof zeros);
    CHECK_EQ(fat_write(0, "IC-705", zeros, 512 * v.spc, 0x5B87, 0), 0);
    for (uint32_t i = 0; i < v.root_sectors * 512; i += 32) {
        uint8_t *e = image + v.root_lba * 512 + i;

        if (!memcmp(e, "IC-705     ", 11)) {
            e[11] = 0x10;
            e[28] = e[29] = e[30] = e[31] = 0;
        }
    }
    cache_valid = 0;
    CHECK_EQ(fat_find_in(0, "IC-705", 1, &cluster, &size), 0);
    ic705_dir = cluster;
}

/* as after a restart: nothing read, the defaults in RAM */
static void restart(void)
{
    static struct settings defaults;    /* settings.c's, as at the first call */
    static int kept;

    if (!kept) {
        defaults = now;
        kept = 1;
    }
    now = defaults;
    loaded = 0;
    from = -1;
    counts[0] = counts[1] = 0;
    dirty = 0;
}

static uint32_t starts(void)
{
    struct settings s;

    settings_get(&s);
    return s.starts;
}

static const char *info(void)
{
    host_text_clear();
    settings_info();
    return host_text;
}

/* a settings file as some version might have written it */
static void put_file(const char *name, uint32_t count, const void *data, int n, int good)
{
    memcpy(file, good ? "IC705SET" : "IC705SEX", 8);
    put_le(file + 8, 1, 2);
    put_le(file + 10, n, 2);
    put_le(file + 12, count, 4);
    memcpy(file + HEADER, data, n);
    put_le(file + 16, crc32(file + HEADER, n), 4);
    CHECK_EQ(fat_write(ic705_dir, name, file, HEADER + n, 0x5B87, 0), 0);
}

static void test_no_card(void)
{
    restart();
    ic705_dir = 0;
    settings_load();
    CHECK_EQ(starts(), 0);
    CHECK_EQ(settings_save(), E_NOCARD);
    CHECK(host_same(info(), "settings: the defaults, not saved (card: not read)\n"));
}

static void test_in_turn(void)
{
    restart();
    settings_load();
    CHECK_EQ(starts(), 1);
    CHECK(host_same(info(), "settings: the defaults, no file yet; started 1 times\n"));

    for (int i = 1; i <= 4; i++) {      /* BIN, BAK, BIN, BAK */
        CHECK_EQ(settings_save(), 0);
        restart();
        settings_load();
        CHECK_EQ(from, (i - 1) % 2);
        CHECK_EQ(counts[from], i);
        CHECK_EQ(starts(), i + 1);
    }
    CHECK(host_same(info(), "settings: SETTINGS.BAK, saved 4 times, started 5 times\n"));
}

static void test_damaged(void)
{
    uint32_t s7 = 7, s9 = 9;

    put_file("SETTINGS.BIN", 20, &s7, 4, 1);
    put_file("SETTINGS.BAK", 21, &s9, 4, 1);
    restart();
    settings_load();
    CHECK_EQ(starts(), 10);             /* the higher count */

    put_file("SETTINGS.BAK", 22, &s9, 4, 0);   /* bad magic */
    restart();
    settings_load();
    CHECK_EQ(starts(), 8);

    put_file("SETTINGS.BAK", 23, &s9, 4, 1);
    file[HEADER] ^= 1;                  /* the data no longer fits its CRC */
    CHECK_EQ(fat_write(ic705_dir, "SETTINGS.BAK", file, HEADER + 4, 0x5B87, 0), 0);
    restart();
    settings_load();
    CHECK_EQ(starts(), 8);

    /* the next save goes over the bad one, the good one stays */
    CHECK_EQ(settings_save(), 0);
    CHECK_EQ(from, 1);
    CHECK_EQ(counts[1], 21);
    restart();
    settings_load();
    CHECK_EQ(starts(), 9);
}

static void test_layouts(void)
{
    /* a newer layout: one more field, whatever the size now */
    uint32_t longer[sizeof(struct settings) / 4 + 1] = { 30 };

    longer[sizeof longer / 4 - 1] = 99;
    CHECK(sizeof longer > sizeof(struct settings));
    put_file("SETTINGS.BIN", 40, longer, sizeof longer, 1);
    put_file("SETTINGS.BAK", 0, "", 0, 0);
    restart();
    settings_load();
    CHECK_EQ(starts(), 31);

    put_file("SETTINGS.BIN", 41, "", 0, 1);    /* an older one: no fields */
    restart();
    settings_load();
    CHECK_EQ(starts(), 1);              /* the default, counted */

    /* the layout before bt_af: 116 bytes, its padding 113..115 anything */
    {
        uint8_t old[116];
        struct settings s;

        CHECK_EQ((int)offsetof(struct settings, bt_af), 116);
        memset(old, 0, sizeof old);
        put_file("SETTINGS.BIN", 50, old, sizeof old, 1);
        restart();
        settings_load();
        settings_get(&s);
        CHECK_EQ(s.bt_af, 0x33);        /* stock's default, not the padding */
    }
}

/* a change goes to the card SETTINGS_SAVE_DELAY_MS after the last one, once */
static void test_delayed_save(void)
{
    struct settings s;

    restart();
    settings_load();
    host_rtos_ticks = 1000;
    settings_poll();
    CHECK_EQ(from, -1);                 /* a start alone: no write */

    settings_get(&s);
    s.af = 40;
    s.rx_saved = 1;
    settings_set(&s);
    host_rtos_ticks = 1000 + SETTINGS_SAVE_DELAY_MS - 1;
    settings_poll();
    CHECK_EQ(from, -1);                 /* not yet */
    host_rtos_ticks++;
    settings_poll();
    CHECK_EQ(from, 0);
    CHECK_EQ(counts[0], 1);

    settings_set(&s);                   /* the same again: nothing to save */
    host_rtos_ticks += 2 * SETTINGS_SAVE_DELAY_MS;
    settings_poll();
    CHECK_EQ(counts[1], 0);

    restart();
    settings_load();
    settings_get(&s);
    CHECK_EQ(s.af, 40);
    CHECK_EQ(s.rx_saved, 1);
}

int main(void)
{
    make_card();
    test_no_card();
    make_card();
    test_in_turn();
    test_damaged();
    test_layouts();
    make_card();
    test_delayed_save();
    return check_done("test_settings");
}
