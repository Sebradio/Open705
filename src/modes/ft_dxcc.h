#ifndef MODES_FT_DXCC_H
#define MODES_FT_DXCC_H

#include <stdint.h>

#define FT_FLAG_W 16
#define FT_FLAG_H 12

struct ft_dxcc_hit {
    uint16_t entity_id;
    const char *name_fr;            /* Compact French QTH/country name (<= 11 chars) */
    const uint8_t *flag_packed;     /* 16 RGB565 palette entries + 4-bit pixels, or NULL */
};

/* Unpack a flag into FT_FLAG_W * FT_FLAG_H RGB565 pixels */
void ft_flag_expand(const uint8_t *packed, uint16_t *out);

/* Exact CTY.DAT lookup (exact call overrides + portable handling + longest prefix).
 * Returns 1 if matched, 0 otherwise. */
int ft_dxcc_lookup(const char *call, struct ft_dxcc_hit *out);

/* Convert 4- or 6-char Maidenhead locator to lat/lon * 1e6. Returns 1 if valid. */
int ft_grid_to_latlon(const char *grid, int32_t *lat_e6, int32_t *lon_e6);

/* Convert lat/lon * 1e6 to 4-char Maidenhead locator. */
void ft_latlon_to_grid4(int32_t lat_e6, int32_t lon_e6, char out[5]);

/* Great-circle distance in km (using map_dist_bearing). Returns -1 if unknown. */
int ft_distance_km(int my_has_ll, int32_t my_lat_e6, int32_t my_lon_e6,
                   const char *my_grid, const char *rx_grid);

#endif
