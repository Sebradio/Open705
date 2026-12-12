/* fat.c on card images in RAM, FAT16 and FAT32, made by mkfs.vfat and
 * checked by fsck.fat after the writes */
#include <stdio.h>
#include <stdlib.h>
#include "host.h"
#include "../fs/fat.c"

#define DATE 0x5B87

static uint8_t *image;
static long image_size;

static int make_image(const char *file, const char *mkfs, int kbytes)
{
    char cmd[200];
    FILE *fp;

    format(cmd, sizeof cmd, "rm -f %s; %s %s %d >/dev/null", file, mkfs, file, kbytes);
    if (system(cmd))
        return 0;
    fp = fopen(file, "rb");
    if (!fp)
        return 0;
    fseek(fp, 0, SEEK_END);
    image_size = ftell(fp);
    rewind(fp);
    image = realloc(image, image_size);
    image_size = fread(image, 1, image_size, fp);
    fclose(fp);
    host_card(image, image_size);
    return 1;
}

/* the image back to its file, then fsck.fat on it: 1 if clean */
static int fsck(const char *file)
{
    char cmd[200];
    FILE *fp = fopen(file, "wb");

    fwrite(image, 1, image_size, fp);
    fclose(fp);
    format(cmd, sizeof cmd, "fsck.fat -n %s >fsck.out 2>&1 || cat fsck.out", file);
    return system(cmd) == 0;
}

static uint8_t data[300 * 1024] __attribute__((aligned(4)));
static uint8_t back[300 * 1024 + 512] __attribute__((aligned(4)));

static void fill(uint32_t n, unsigned seed)
{
    for (uint32_t i = 0; i < n; i++)
        data[i] = (uint8_t)(i * 7 + seed + (i >> 8));
}

/* \name has exactly data[0..n) */
static int holds(const char *name, uint32_t n)
{
    uint32_t cluster, size;

    if (fat_find_in(0, name, 0, &cluster, &size) || size != n)
        return 0;
    if (fat_load(cluster, size, back, sizeof back))
        return 0;
    return memcmp(back, data, n) == 0;
}

static int listed;

static void count_entry(const char *name, uint32_t size, int is_dir, void *ctx)
{
    if (host_same(name, ctx))
        listed++;
}

static void test_volume(const char *file, const char *mkfs, int kbytes, const char *type)
{
    uint32_t cluster, size;
    char name[13];
    int r = 0, n;

    if (!make_image(file, mkfs, kbytes)) {
        CHECK(!"mkfs.vfat made an image");
        return;
    }
    CHECK_EQ(fat_mount(), 0);
    CHECK_STR(fat_type(), type);
    CHECK_EQ(fat_find_in(0, "NONE.TXT", 0, &cluster, &size), E_NOFILE);

    /* a new file, then one over several clusters */
    fill(1000, 1);
    CHECK_EQ(fat_write(0, "hello.txt", data, 1000, DATE, 0), 0);
    CHECK(holds("HELLO.TXT", 1000));
    fill(sizeof data, 2);
    CHECK_EQ(fat_write(0, "BIG.BIN", data, sizeof data, DATE, 0), 0);
    CHECK(holds("BIG.BIN", sizeof data));

    /* replaced: longer, then shorter; the old clusters go back */
    fill(5000, 3);
    CHECK_EQ(fat_write(0, "HELLO.TXT", data, 5000, DATE, 0), 0);
    CHECK(holds("HELLO.TXT", 5000));
    fill(10, 4);
    CHECK_EQ(fat_write(0, "HELLO.TXT", data, 10, DATE, 0), 0);
    CHECK(holds("HELLO.TXT", 10));
    CHECK_EQ(fat_find_in(0, "HELLO.TXT", 1, &cluster, &size), E_NOFILE);   /* not a directory */

    listed = 0;
    CHECK_EQ(fat_dir(0, count_entry, "HELLO.TXT"), 0);
    CHECK_EQ(listed, 1);
    CHECK(fsck(file));

    /* in parts (64 KB, 64 KB, the rest), as a big put writes; a file only
     * at the end, and a cancelled one leaves nothing behind */
    {
        struct fat_stream s = { 0, 0, 0 };

        fill(sizeof data, 5);
        CHECK_EQ(fat_stream_add(&s, data, 65536), 0);
        CHECK_EQ(fat_stream_add(&s, data + 65536, 65536), 0);
        CHECK_EQ(fat_find_in(0, "PARTS.BIN", 0, &cluster, &size), E_NOFILE);
        CHECK_EQ(fat_stream_add(&s, data + 131072, 70000), 0);
        CHECK_EQ(fat_stream_end(&s, 0, "PARTS.BIN", DATE, 0), 0);
        CHECK(holds("PARTS.BIN", 201072));
        CHECK_EQ(fat_stream_add(&s, data, 65536), 0);
        fat_stream_cancel(&s);
        CHECK_EQ(s.first, 0);
        CHECK_EQ(fat_find_in(0, "GONE.BIN", 0, &cluster, &size), E_NOFILE);
        CHECK(fsck(file));
        fill(10, 4);                    /* HELLO.TXT's, for the checks below */
    }

    /* and again after mounting afresh */
    CHECK_EQ(fat_mount(), 0);
    CHECK(holds("HELLO.TXT", 10));

    /* files until the directory is full: the error, and nothing broken */
    for (n = 0; n < 2000 && !(r = fat_write(0, (format(name, sizeof name, "F%d.DAT", n), name),
                                            data, 10, DATE, 0)); n++)
        ;
    CHECK_EQ(r, E_DIRFULL);
    CHECK(n > 10);
    CHECK(holds("HELLO.TXT", 10));
    CHECK(fsck(file));
}

int main(void)
{
    test_volume("card16.img", "mkfs.vfat -C -F 16", 32768, "FAT16");
    test_volume("card32.img", "mkfs.vfat -C -F 32 -s 1", 66000, "FAT32");
    return check_done("test_fat");
}
