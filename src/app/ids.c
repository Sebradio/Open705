/* The DMR ID database (ids.h): OpenDMR's ODID format, read from a file on
 * the card a few sectors at a time. The lookup is OpenDMR's
 * src/services/dmr_ids.c (ours_info(), the same author), its flash reads
 * made reads of the file, through a small sector cache.
 *
 * The file (OpenDMR tools/ids/id_db.py's layout): the 80-byte header in
 * its first 4 KB, then the database from the header's "base" (the
 * header's offsets count from there):
 *   header: "ODID", version 1, 3 reserved, records, blocks, countries,
 *           base, size, reserved, the offsets of the block index, the
 *           prefix map, the country names, the country directory, the
 *           names, the other places; the fields' bit-width classes
 *           (5 x 4); a CRC
 *   block index: the first ID of each 4 KB block (u32)
 *   block: 0xD1, 0, record count (u16), the records bit packed
 *   lists: count (u32), the offset of each 16th entry, then the entries
 *          front coded (shared bytes u8, length u8, the bytes)
 * A record: [id - previous] [callsign] [name] [place], each a number of
 * a class (2 bits) and that class's width. */
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "ids.h"
#include "lib.h"
#include "remote.h"
#include "sd.h"

#define BLOCK      4096
#define BLOCK_MARK 0xD1
#define CHUNK      16           /* a list's entries from each 16th */
#define MAX_IDS    10000000
#define TEXT_MAX   80           /* a list's entry: 2 + 60 bytes from the tool */
#define BODY_AT    4096         /* the file: the header's 4 KB, then the base */
#define MAX_CLUSTERS 4096       /* 4 MB in clusters of 1 KB or more */

enum { FIELD_DELTA = 0, FIELD_CALL, FIELD_NAME, FIELD_PLACE, FIELD_OTHER, FIELDS };

struct odid_header {
    char magic[4];
    uint8_t version;
    uint8_t reserved[3];
    uint32_t records, blocks, countries, base, size, reserved2;
    uint32_t index, prefix, country_names, directory, names, other;    /* from the base */
    uint8_t classes[FIELDS][4];
    uint32_t crc;
};
_Static_assert(sizeof(struct odid_header) == 80, "OpenDMR tools/ids/id_db.py's header");

/* ---- the file, in the remote task ---- */

static struct odid_header h;
static int valid;               /* h is a good header of the file mapped */
static uint32_t file_cluster, file_size;
static uint32_t lba[MAX_CLUSTERS], spc;
static int clusters;
static int status = 1;          /* for "ids": 0 open, else an E_ code; 1 not looked at */
static uint32_t lookups, found, reads;

#define CACHE 8                 /* sectors */
static uint8_t cache[CACHE][512] __attribute__((aligned(4)));
static uint32_t cache_sector[CACHE];    /* the file's sector number + 1; 0: empty */
static int cache_next;

/* the file's sector @n (512 bytes), cached; 0 on an error */
static const uint8_t *sector(uint32_t n)
{
    uint32_t per = spc;

    for (int i = 0; i < CACHE; i++)
        if (cache_sector[i] == n + 1)
            return cache[i];
    if (n / per >= (uint32_t)clusters)
        return 0;
    int i = cache_next;
    cache_next = (cache_next + 1) % CACHE;
    cache_sector[i] = 0;
    if (sd_read(lba[n / per] + n % per, 1, cache[i]))
        return 0;
    reads++;
    cache_sector[i] = n + 1;
    return cache[i];
}

/* @length bytes of the file from @at; 0 if they are not all there */
static int file_read(uint32_t at, void *data, uint32_t length)
{
    uint8_t *d = data;

    if (at > file_size || length > file_size - at)
        return 0;
    while (length) {
        const uint8_t *s = sector(at / 512);
        uint32_t o = at % 512, n = 512 - o < length ? 512 - o : length;

        if (!s)
            return 0;
        memcpy(d, s + o, n);
        d += n;
        at += n;
        length -= n;
    }
    return 1;
}

/* the database's (offsets from the base): a read that does not fit in it
 * is refused */
static int db_read(uint32_t offset, void *data, uint32_t length)
{
    return offset < h.size && length <= h.size - offset && file_read(BODY_AT + offset, data, length);
}

static uint32_t db_u32(uint32_t offset)
{
    uint32_t value = 0;

    (void)db_read(offset, &value, 4);  /* little endian, as the ARM */
    return value;
}

/* the file again if it changed (a new one put on the card): its map and
 * header */
static void open_file(void)
{
    uint32_t c, s;
    int r;

    if (!ic705_dir && (r = card_open())) {
        status = r;
        valid = 0;
        return;
    }
    if ((r = fat_find_in(ic705_dir, IDS_FILE, 0, &c, &s))) {
        status = r;
        valid = 0;
        return;
    }
    if (valid && c == file_cluster && s == file_size)
        return;
    valid = 0;
    file_cluster = c;
    file_size = s;
    memset(cache_sector, 0, sizeof cache_sector);
    if ((r = fat_map(c, s, lba, MAX_CLUSTERS, &spc)) < 0) {
        status = r;
        return;
    }
    clusters = r;
    if (!file_read(0, &h, sizeof h) || memcmp(h.magic, "ODID", 4) || h.version != 1 || !h.records ||
        !h.blocks || h.countries >= 255 || h.size > file_size - BODY_AT || h.blocks > h.size / BLOCK) {
        status = E_UNUSABLE;
        return;
    }
    for (int f = 0; f < FIELDS; f++)
        for (int k = 0; k < 4; k++)
            if (h.classes[f][k] > 24) {
                status = E_UNUSABLE;
                return;
            }
    valid = 1;
    status = 0;
}

/* ---- OpenDMR's dmr_ids.c, its reads ours ---- */

/* entry @n of a list: its bytes, NUL terminated (cut to @size), *count;
 * 0: no such entry */
static int list_entry_bytes(uint32_t list, uint32_t n, char *out, uint32_t size, uint32_t *count)
{
    char text[TEXT_MAX + 1];
    uint32_t at, length = 0;

    if (n >= db_u32(list) || !db_read(list + 4 + 4 * (n / CHUNK), &at, 4))
        return 0;
    at += list;
    for (uint32_t i = 0; i <= n % CHUNK; i++) {
        uint8_t head[2];        /* shared, length */

        if (!db_read(at, head, 2) || head[0] > length || head[0] + head[1] > TEXT_MAX ||
            (head[1] > 0 && !db_read(at + 2, &text[head[0]], head[1])))
            return 0;
        length = head[0] + head[1];
        at += 2 + head[1];
    }
    if (length >= size)
        length = size - 1;
    memcpy(out, text, length);
    out[length] = 0;
    if (count)
        *count = length;
    return 1;
}

static int list_entry(uint32_t list, uint32_t n, char *out, uint32_t size)
{
    return list_entry_bytes(list, n, out, size, 0);
}

/* the country number of an ID (its first 3 digits), 0xFF: none */
static uint8_t country_of(uint32_t id)
{
    uint8_t country = 0xFF;

    if (id < MAX_IDS)
        (void)db_read(h.prefix + id / 10000, &country, 1);
    return country < h.countries ? country : 0xFF;
}

/* a block's records, bit packed (most significant bit first) */
struct bits {
    uint32_t at;                /* of the block's bits, from the base */
    uint32_t bit;
    uint32_t buffer_at;         /* byte of buffer[0] */
    uint8_t buffer[32];
    int failed;
};

static uint32_t get_bits(struct bits *r, int width)
{
    uint32_t value = 0;

    while (width > 0) {
        uint32_t byte = r->bit / 8;
        int used = (int)(r->bit % 8);
        int take = 8 - used < width ? 8 - used : width;

        if (byte >= BLOCK - 4) {
            r->failed = 1;
            return 0;
        }
        if (byte < r->buffer_at || byte >= r->buffer_at + sizeof r->buffer) {
            uint32_t left = BLOCK - 4 - byte;

            r->buffer_at = byte;
            if (!db_read(r->at + byte, r->buffer, left < sizeof r->buffer ? left : sizeof r->buffer)) {
                r->failed = 1;
                return 0;
            }
        }
        value = value << take | (r->buffer[byte - r->buffer_at] >> (8 - used - take) & ((1u << take) - 1));
        r->bit += take;
        width -= take;
    }
    return value;
}

/* a number: a class (2 bits), then that class's width of bits */
static uint32_t get_number(struct bits *r, int field)
{
    uint32_t c = get_bits(r, 2), base = 0;

    for (uint32_t i = 0; i < c; i++)
        base += 1u << h.classes[field][i];
    return base + get_bits(r, h.classes[field][c]);
}

static void get_text(struct bits *r, char *out, uint32_t size)
{
    uint32_t length = get_bits(r, 8);

    out[0] = 0;
    for (uint32_t i = 0; i < length; i++) {
        char c = (char)get_bits(r, 8);

        if (i + 1 < size) {
            out[i] = c;
            out[i + 1] = 0;
        }
    }
}

static const uint8_t SUFFIX_BITS[5] = { 0, 5, 10, 15, 19 };

static int lookup(uint32_t id, struct ids_info *info)
{
    uint32_t low = 0, high = h.blocks - 1, block, current;
    uint8_t head[4];
    struct bits r = { .buffer_at = 0xFFFFFFFF };
    /* what the target has, kept from the record that gave it */
    uint32_t call_id = 0, call_prefix = 0;      /* 0: call_text is the whole callsign */
    char call_text[sizeof info->callsign] = "";
    uint32_t name_no = 0;                       /* 0: info->name has it */
    uint32_t place_country = 0xFF, place_no = 0;

    if (id < db_u32(h.index) || id >= MAX_IDS)
        return 0;
    while (low < high) {
        uint32_t middle = (low + high + 1) / 2;

        if (db_u32(h.index + 4 * middle) <= id)
            low = middle;
        else
            high = middle - 1;
    }
    block = low;
    if (!db_read(block * BLOCK, head, sizeof head) || head[0] != BLOCK_MARK)
        return 0;
    r.at = block * BLOCK + 4;
    current = db_u32(h.index + 4 * block);
    memset(info, 0, sizeof *info);

    for (uint32_t n = 0; n < (uint32_t)(head[2] | head[3] << 8); n++) {
        uint32_t symbol;

        if (n > 0)
            current += get_number(&r, FIELD_DELTA);
        symbol = get_number(&r, FIELD_CALL);
        if (symbol == 1) {
            get_text(&r, call_text, sizeof call_text);
            call_prefix = 0;
        } else if (symbol >= 2) {
            uint32_t length = get_bits(&r, 3);
            uint32_t value = get_bits(&r, length < 5 ? SUFFIX_BITS[length] : 0);

            call_id = current;
            call_prefix = symbol - 1;
            call_text[length < 5 ? length : 0] = 0;
            for (int i = (int)length - 1; i >= 0 && length < 5; i--) {
                call_text[i] = (char)('A' + value % 26);
                value /= 26;
            }
        }
        name_no = get_number(&r, FIELD_NAME);
        if (name_no == 0)
            get_text(&r, info->name, sizeof info->name);
        symbol = get_number(&r, FIELD_PLACE);
        if (symbol == 1) {
            uint32_t other = 0xFFFFFFFF;        /* not readable: no place */

            (void)db_read(h.other + 4 * get_number(&r, FIELD_OTHER), &other, 4);
            place_country = other >> 24;
            place_no = other & 0xFFFFFF;
        } else if (symbol >= 2) {
            place_country = country_of(current);
            place_no = symbol - 2;
        }
        if (r.failed || current > id)
            return 0;
        if (current == id)
            break;
    }
    if (current != id)
        return 0;

    /* the target's texts from the lists */
    if (call_prefix > 0) {
        char prefix[sizeof info->callsign];
        uint8_t country = country_of(call_id);

        if (country == 0xFF || !list_entry(db_u32(h.directory + 12 * country), call_prefix - 1, prefix, sizeof prefix))
            return 0;
        format(info->callsign, sizeof info->callsign, "%s%s", prefix, call_text);
    } else {
        format(info->callsign, sizeof info->callsign, "%s", call_text);
    }
    if (name_no > 0 && !list_entry(h.names, name_no - 1, info->name, sizeof info->name))
        return 0;
    if (place_country < h.countries) {
        char place[TEXT_MAX + 1];
        uint32_t length = 0, lists = h.directory + 12 * place_country;

        if (list_entry_bytes(db_u32(lists + 8), place_no, place, sizeof place, &length) && length >= 2) {
            uint32_t state = (uint32_t)(uint8_t)place[0] << 8 | (uint8_t)place[1];

            format(info->city, sizeof info->city, "%s", &place[2]);
            if (state != 0xFFFF)
                (void)list_entry(db_u32(lists + 4), state, info->state, sizeof info->state);
        }
        (void)list_entry(h.country_names, place_country, info->country, sizeof info->country);
    }
    return 1;
}

/* ---- the answers, between the tasks ---- */

#define ANSWERS 16
static struct {
    uint32_t id;
    int state;                  /* 0 empty, 1 asked, 2 found, 3 not found */
    struct ids_info info;
} answers[ANSWERS];
static int answer_next;

void ids_want(uint32_t id)
{
    taskENTER_CRITICAL();
    int i;
    for (i = 0; i < ANSWERS && !(answers[i].state && answers[i].id == id); i++)
        ;
    if (i == ANSWERS) {         /* not asked yet: the oldest slot */
        i = answer_next;
        answer_next = (answer_next + 1) % ANSWERS;
        answers[i].id = id;
        answers[i].state = 1;
    }
    taskEXIT_CRITICAL();
}

int ids_get(uint32_t id, struct ids_info *out)
{
    int r = -1;

    taskENTER_CRITICAL();
    for (int i = 0; i < ANSWERS; i++)
        if (answers[i].id == id && answers[i].state >= 2) {
            r = answers[i].state == 2;
            if (r)
                *out = answers[i].info;
            break;
        }
    taskEXIT_CRITICAL();
    return r;
}

void ids_poll(void)
{
    for (int i = 0; i < ANSWERS; i++) {
        uint32_t id;
        struct ids_info info;
        int ok;

        taskENTER_CRITICAL();
        id = answers[i].state == 1 ? answers[i].id : 0;
        taskEXIT_CRITICAL();
        if (!id)
            continue;
        open_file();
        lookups++;
        ok = valid && lookup(id, &info);
        found += ok;
        taskENTER_CRITICAL();
        if (answers[i].id == id && answers[i].state == 1) {
            if (ok)
                answers[i].info = info;
            answers[i].state = ok ? 2 : 3;
        }
        taskEXIT_CRITICAL();
    }
}

void ids_report(void)
{
    open_file();
    if (status)
        say("%s: %s\n", IDS_FILE, status == 1 ? "not looked at" : error_name(status));
    else
        say("%s: %lu bytes, %lu records in %lu blocks, %lu countries, clusters of %lu sectors\n", IDS_FILE,
            file_size, h.records, h.blocks, h.countries, spc);
    say("lookups %lu, found %lu, sectors read %lu\n", lookups, found, reads);
}
