/* fat.c: FAT16/FAT32 on the SD card. Functions return 0 or an E_ code;
 * a directory is given by its first cluster, 0 for the root. */
#ifndef FAT_H
#define FAT_H

#include <stdint.h>

int fat_mount(void);
const char *fat_type(void);             /* "FAT16" or "FAT32" */
int fat_find(const char *name, uint32_t *cluster, uint32_t *size);   /* in the root */
/* @name (8.3) in @dir; a directory if @want_dir */
int fat_find_in(uint32_t dir, const char *name, int want_dir, uint32_t *cluster, uint32_t *size);
int fat_load(uint32_t cluster, uint32_t size, uint8_t *dest, uint32_t room);
/* Replace or create file @name in @dir; @date and @time in the FAT format.
 * @data 4-byte aligned. */
int fat_write(uint32_t dir, const char *name, const uint8_t *data, uint32_t size,
              uint16_t date, uint16_t time);
/* Delete file @name from @dir; E_NOFILE if there is none. */
int fat_delete(uint32_t dir, const char *name);
/* A file written in parts, bigger than RAM holds: fat_stream_add() each
 * part (4-byte aligned; all but the last a whole number of clusters: a
 * multiple of 64 KB is), then fat_stream_end() names it, replacing a file
 * of that name; nothing is a file until then. fat_stream_cancel() gives
 * the clusters back. A failed add or end has already cancelled. */
struct fat_stream {
    uint32_t first, last, size;         /* the chain so far; zeros at the start */
};
int fat_stream_add(struct fat_stream *s, const uint8_t *data, uint32_t n);
int fat_stream_end(struct fat_stream *s, uint32_t dir, const char *name, uint16_t date,
                   uint16_t time);
void fat_stream_cancel(struct fat_stream *s);

/* A file read in parts, not loaded whole (a big one: the ID database):
 * the first sector of each of its clusters into @lba (up to @max), and
 * the sectors per cluster into *spc; the clusters' count, or an E_ code.
 * Byte @o of the file is then in sector lba[o / (512 * spc)] + o / 512 % spc,
 * for sd_read(). */
int fat_map(uint32_t cluster, uint32_t size, uint32_t *lba, int max, uint32_t *spc);
/* @fn for each entry of @dir */
int fat_dir(uint32_t dir, void (*fn)(const char *name, uint32_t size, int is_dir, void *ctx),
            void *ctx);

#endif
