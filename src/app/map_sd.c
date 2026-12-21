/* Offline OpenStreetMap tile reader for \IC-705\MAP.BIN (map_sd.h).
 * Runs SD reads strictly inside remote_task (card_poll). */
#include <stddef.h>
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "remote.h"
#include "sd.h"
#include "map_sd.h"

#define MAP_MAX_CLUSTERS 4096           /* up to 64 MB on 16 KB clusters / 128 MB on 32 KB clusters */
#define MAP_CHUNK_SECS   8              /* 4 KB row chunk buffer (16 rows of 128x2 B) */

struct map_hdr {
    char     magic[8];
    uint16_t tile_size;
    uint16_t n_tiles;
    int32_t  center_lat_e6;
    int32_t  center_lon_e6;
    uint8_t  min_zoom;
    uint8_t  max_zoom;
    uint8_t  default_zoom;
    uint8_t  reserved;
    uint32_t index_off;
    uint32_t data_off;
};

struct map_entry {
    uint8_t  z;
    uint8_t  pad[3];
    uint32_t x;
    uint32_t y;
    uint32_t off;
};

uint16_t map_canvas[MAP_VIEW_W * MAP_VIEW_H];

static struct map_info info;
static uint32_t file_cluster, file_size, spc;
static uint32_t lba[MAP_MAX_CLUSTERS];
static int clusters;
static uint32_t index_off;
static uint8_t sec_buf[MAP_CHUNK_SECS * 512] __attribute__((aligned(4)));

/* GUI -> remote_task request */
static volatile int req_reload = 1;
static volatile int req_render;
static volatile int req_zoom = 10;
static volatile int32_t req_lat_e6 = 47470000;
static volatile int32_t req_lon_e6 = -550000;

/* ---- Pure soft-float Web Mercator math (zero VFP / zero -lm) ---- */
static const double PI_D = 3.14159265358979323846;

static double sin_d(double x)
{
    double x2 = x * x;
    return x * (1.0 - x2 * (1.0 / 6.0 - x2 * (1.0 / 120.0 - x2 * (1.0 / 5040.0 - x2 / 362880.0))));
}

static double cos_d(double x)
{
    double x2 = x * x;
    return 1.0 - x2 * (0.5 - x2 * (1.0 / 24.0 - x2 * (1.0 / 720.0 - x2 / 40320.0)));
}

static double sqrt_d(double x)
{
    if (x <= 0.0)
        return 0.0;
    double g = x > 1.0 ? x * 0.5 : 1.0;
    for (int i = 0; i < 16; i++)
        g = 0.5 * (g + x / g);
    return g;
}

static double atan_unit(double z)
{
    /* |z| <= 1, accurate to < 0.002 rad (~0.1 deg) */
    double z2 = z * z;
    return z / (1.0 + 0.28 * z2);
}

static double atan2_d(double y, double x)
{
    if (x == 0.0 && y == 0.0)
        return 0.0;
    double ax = x < 0.0 ? -x : x;
    double ay = y < 0.0 ? -y : y;
    double a = ax >= ay ? atan_unit(ay / ax) : (0.5 * PI_D - atan_unit(ax / ay));
    if (x < 0.0) a = PI_D - a;
    if (y < 0.0) a = -a;
    return a;
}

void map_dist_bearing(int32_t lat1_e6, int32_t lon1_e6,
                      int32_t lat2_e6, int32_t lon2_e6,
                      int *dist_km10, int *bearing_deg)
{
    double deg2rad = PI_D / 180.0;
    double lat1 = (double)lat1_e6 * 1e-6 * deg2rad;
    double lat2 = (double)lat2_e6 * 1e-6 * deg2rad;
    double dlat = lat2 - lat1;
    double dlon = (double)(lon2_e6 - lon1_e6) * 1e-6 * deg2rad;
    double dy = dlat * 6371.0;
    double dx = dlon * cos_d(0.5 * (lat1 + lat2)) * 6371.0;
    double dist = sqrt_d(dx * dx + dy * dy);
    double brg = atan2_d(dx, dy) * (180.0 / PI_D);

    if (brg < 0.0)
        brg += 360.0;
    if (dist_km10)
        *dist_km10 = (int)(dist * 10.0 + 0.5);
    if (bearing_deg)
        *bearing_deg = ((int)(brg + 0.5)) % 360;
}

static double ln_d(double u)
{
    int e = 0;
    while (u > 1.41421356237) { u *= 0.5; e++; }
    while (u < 0.70710678118) { u *= 2.0; e--; }
    double t = (u - 1.0) / (u + 1.0);
    double t2 = t * t;
    double l = 2.0 * t * (1.0 + t2 * (1.0 / 3.0 + t2 * (1.0 / 5.0 + t2 * (1.0 / 7.0 + t2 / 9.0))));
    return l + (double)e * 0.6931471805599453;
}

static double lat_to_ynorm(int32_t lat_e6)
{
    if (lat_e6 > 85000000) lat_e6 = 85000000;
    if (lat_e6 < -85000000) lat_e6 = -85000000;
    double rad = (double)lat_e6 * (PI_D / 180000000.0);
    double s = sin_d(rad);
    double merc = 0.5 * ln_d((1.0 + s) / (1.0 - s));
    return 0.5 * (1.0 - merc / PI_D);
}

void map_latlon_to_world(int zoom, int tile_size, int32_t lat_e6, int32_t lon_e6,
                         int32_t *wx, int32_t *wy)
{
    double world = (double)((uint32_t)tile_size << zoom);
    double xn = ((double)lon_e6 / 1000000.0 + 180.0) / 360.0;
    double yn = lat_to_ynorm(lat_e6);

    if (xn < 0.0) xn = 0.0;
    if (xn > 1.0) xn = 1.0;
    if (yn < 0.0) yn = 0.0;
    if (yn > 1.0) yn = 1.0;
    if (wx) *wx = (int32_t)(xn * world + 0.5);
    if (wy) *wy = (int32_t)(yn * world + 0.5);
}

void map_world_to_latlon(int zoom, int tile_size, int32_t wx, int32_t wy,
                         int32_t *lat_e6, int32_t *lon_e6)
{
    double world = (double)((uint32_t)tile_size << zoom);
    double xn = (double)wx / world;
    double yn = (double)wy / world;

    if (xn < 0.0) xn = 0.0;
    if (xn > 1.0) xn = 1.0;
    if (yn < 0.0) yn = 0.0;
    if (yn > 1.0) yn = 1.0;
    if (lon_e6)
        *lon_e6 = (int32_t)((xn * 360.0 - 180.0) * 1000000.0);
    if (lat_e6) {
        /* Binary search inverse of lat_to_ynorm (exact to 1e-6 deg in 28 steps) */
        int32_t lo = -85000000, hi = 85000000;
        for (int i = 0; i < 28; i++) {
            int32_t mid = lo + (hi - lo) / 2;
            if (lat_to_ynorm(mid) > yn)
                lo = mid;
            else
                hi = mid;
        }
        *lat_e6 = lo + (hi - lo) / 2;
    }
}

/* ---- Low-level SD sector reader for mapped MAP.BIN ---- */
static int read_sectors(uint32_t file_sec, uint32_t count, uint8_t *dst)
{
    while (count > 0) {
        uint32_t cl = file_sec / spc;
        uint32_t off_in_cl = file_sec % spc;
        if (cl >= (uint32_t)clusters)
            return 0;
        uint32_t run = spc - off_in_cl;
        if (run > count)
            run = count;
        if (sd_read(lba[cl] + off_in_cl, run, dst))
            return 0;
        dst += run * 512u;
        file_sec += run;
        count -= run;
    }
    return 1;
}

static int read_bytes(uint32_t at, void *dst, uint32_t len)
{
    uint8_t *d = dst;

    if (at > file_size || len > file_size - at)
        return 0;
    while (len > 0) {
        uint32_t sec = at / 512u;
        uint32_t o = at % 512u;
        uint32_t n = 512u - o < len ? 512u - o : len;
        if (!read_sectors(sec, 1, sec_buf))
            return 0;
        memcpy(d, sec_buf + o, n);
        d += n;
        at += n;
        len -= n;
    }
    return 1;
}

static void open_map_file(void)
{
    uint32_t c, sz;
    struct map_hdr h;
    int r;

    if (!ic705_dir && (r = card_open())) {
        info.ready = 0;
        info.status = r;
        return;
    }
    if ((r = fat_find_in(ic705_dir, MAP_FILE, 0, &c, &sz))) {
        info.ready = 0;
        info.status = r;
        return;
    }
    if (info.ready && c == file_cluster && sz == file_size)
        return;
    info.ready = 0;
    file_cluster = c;
    file_size = sz;
    if ((r = fat_map(c, sz, lba, MAP_MAX_CLUSTERS, &spc)) < 0) {
        info.status = r;
        return;
    }
    clusters = r;
    if (!read_bytes(0, &h, sizeof h) || memcmp(h.magic, "O705MAP1", 8) != 0 ||
        h.tile_size != 128 || h.n_tiles == 0 || h.index_off < 32 ||
        h.data_off < h.index_off + (uint32_t)h.n_tiles * 16u || h.data_off > sz) {
        info.status = E_UNUSABLE;
        return;
    }
    index_off = h.index_off;
    info.tile_size = h.tile_size;
    info.n_tiles = h.n_tiles;
    info.center_lat_e6 = h.center_lat_e6;
    info.center_lon_e6 = h.center_lon_e6;
    info.min_zoom = h.min_zoom;
    info.max_zoom = h.max_zoom;
    info.default_zoom = h.default_zoom;
    info.status = 0;
    info.ready = 1;
}

static int cmp_key(uint8_t z1, uint32_t x1, uint32_t y1,
                   uint8_t z2, uint32_t x2, uint32_t y2)
{
    if (z1 != z2) return z1 < z2 ? -1 : 1;
    if (x1 != x2) return x1 < x2 ? -1 : 1;
    if (y1 != y2) return y1 < y2 ? -1 : 1;
    return 0;
}

/* Binary search tile (z, x, y) in MAP.BIN index; returns file offset or 0 if absent */
static uint32_t find_tile(uint8_t z, uint32_t x, uint32_t y)
{
    int lo = 0, hi = (int)info.n_tiles - 1;
    struct map_entry e;

    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (!read_bytes(index_off + (uint32_t)mid * 16u, &e, 16u))
            return 0;
        int c = cmp_key(e.z, e.x, e.y, z, x, y);
        if (c == 0)
            return e.off;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

/* Draw sleek dark tactical fallback grid into map_canvas */
static void fill_grid_bg(int32_t wx0, int32_t wy0)
{
    const uint16_t bg   = 0x0842;       /* deep slate #0B0F18 */
    const uint16_t grid = 0x1925;       /* subtle cyan-slate grid */

    for (int y = 0; y < MAP_VIEW_H; y++) {
        int gy = ((wy0 + y) & 31) == 0;
        uint16_t *row = &map_canvas[y * MAP_VIEW_W];
        for (int x = 0; x < MAP_VIEW_W; x++) {
            int gx = ((wx0 + x) & 31) == 0;
            row[x] = (gx || gy) ? grid : bg;
        }
    }
}

/* Blit one 128x128 RGB565 tile from SD file offset @off into map_canvas at screen pos (dx, dy) */
static void blit_tile(uint32_t off, int dx, int dy)
{
    const int ts = 128;
    int sx0 = dx < 0 ? -dx : 0;
    int sy0 = dy < 0 ? -dy : 0;
    int sx1 = dx + ts > MAP_VIEW_W ? MAP_VIEW_W - dx : ts;
    int sy1 = dy + ts > MAP_VIEW_H ? MAP_VIEW_H - dy : ts;

    if (sx0 >= sx1 || sy0 >= sy1 || (off & 511u) != 0)
        return;
    uint32_t base_sec = off / 512u;
    int copy_w = sx1 - sx0;

    /* Read 16 rows at a time (16 * 128 * 2 B = 4096 B = 8 sectors) */
    for (int row = sy0; row < sy1; ) {
        int blk_row = row & ~15;
        int blk_end = blk_row + 16;
        if (blk_end > sy1) blk_end = sy1;
        uint32_t sec = base_sec + (uint32_t)(blk_row >> 1);
        int n_secs = ((blk_end - blk_row) + 1) >> 1;
        if (n_secs < 1) n_secs = 1;
        if (n_secs > MAP_CHUNK_SECS) n_secs = MAP_CHUNK_SECS;
        if (!read_sectors(sec, (uint32_t)n_secs, sec_buf))
            return;
        const uint16_t *src = (const uint16_t *)sec_buf;
        for (int r = row; r < blk_end; r++) {
            const uint16_t *srow = src + (r - blk_row) * ts + sx0;
            uint16_t *drow = &map_canvas[(dy + r) * MAP_VIEW_W + (dx + sx0)];
            memcpy(drow, srow, (size_t)copy_w * 2u);
        }
        row = blk_end;
    }
}

static void render_viewport(int zoom, int32_t lat_e6, int32_t lon_e6)
{
    int ts = 128;
    int32_t cx, cy;

    map_latlon_to_world(zoom, ts, lat_e6, lon_e6, &cx, &cy);
    int32_t wx0 = cx - MAP_VIEW_W / 2;
    int32_t wy0 = cy - MAP_VIEW_H / 2;

    fill_grid_bg(wx0, wy0);
    int hits = 0;

    if (info.ready) {
        int32_t max_t = (int32_t)(1u << zoom);
        int32_t tx0 = wx0 >= 0 ? wx0 / ts : (wx0 - ts + 1) / ts;
        int32_t ty0 = wy0 >= 0 ? wy0 / ts : (wy0 - ts + 1) / ts;
        int32_t tx1 = (wx0 + MAP_VIEW_W - 1) / ts;
        int32_t ty1 = (wy0 + MAP_VIEW_H - 1) / ts;

        for (int32_t ty = ty0; ty <= ty1; ty++) {
            if (ty < 0 || ty >= max_t)
                continue;
            for (int32_t tx = tx0; tx <= tx1; tx++) {
                int32_t wtx = tx % max_t;
                if (wtx < 0) wtx += max_t;
                uint32_t off = find_tile((uint8_t)zoom, (uint32_t)wtx, (uint32_t)ty);
                if (off) {
                    blit_tile(off, tx * ts - wx0, ty * ts - wy0);
                    hits++;
                }
            }
        }
    }
    info.last_tiles_hit = hits;
    info.rendered_seq++;
}

void map_sd_get_info(struct map_info *out)
{
    if (out)
        *out = info;
}

void map_sd_reload(void)
{
    req_reload = 1;
}

void map_sd_request(int zoom, int32_t lat_e6, int32_t lon_e6)
{
    if (zoom < 2) zoom = 2;
    if (zoom > 16) zoom = 16;
    req_zoom = zoom;
    req_lat_e6 = lat_e6;
    req_lon_e6 = lon_e6;
    __asm__ volatile("" ::: "memory");
    req_render = 1;
}

void map_sd_poll(void)
{
    if (req_reload) {
        req_reload = 0;
        open_map_file();
        if (info.ready) {
            req_zoom = info.default_zoom ? info.default_zoom : 10;
            req_lat_e6 = info.center_lat_e6;
            req_lon_e6 = info.center_lon_e6;
            req_render = 1;
        }
    }
    if (req_render) {
        req_render = 0;
        render_viewport(req_zoom, req_lat_e6, req_lon_e6);
    }
}
