/* The GNSS receiver (gps.c). */
#ifndef GPS_H
#define GPS_H

#include <stdint.h>

/* a satellite, from GSV (where it is, how well it is heard) and GSA
 * (used for the position) */
enum { GPS_SYS_GPS, GPS_SYS_GLONASS, GPS_SYS_GALILEO, GPS_SYS_BEIDOU, GPS_SYS_QZSS, GPS_SYS_N };
struct gps_sat {
    uint16_t prn;               /* its number as NMEA gives it (GLONASS 65.., QZSS 193..) */
    uint16_t az;                /* azimuth, degrees from north */
    uint8_t sys;                /* GPS_SYS_* */
    uint8_t el;                 /* elevation, degrees */
    int8_t snr;                 /* dB-Hz; < 0 not heard */
    uint8_t used;               /* in the position */
};
#define GPS_SATS 40

struct gps_state {
    int on;                     /* powered, its UART on and the start commands sent */
    int answering;              /* it answered them */
    char version[40];           /* its answer to @GVI */
    /* from the NMEA sentences */
    int fix;                    /* RMC's status A: a position */
    int quality;                /* GGA's fix quality: 0 none, 1 GNSS, 2 DGNSS */
    int sats;                   /* GGA's satellites in use */
    int32_t lat_e6, lon_e6;     /* degrees x 10^6, north and east positive */
    int32_t alt_dm;             /* GGA's altitude above sea level, decimetres */
    int fix_type;               /* GSA: 1 none, 2 2D, 3 3D */
    int hdop_x10;               /* GGA's HDOP x 10; < 0 none */
    struct gps_sat sat[GPS_SATS];   /* the last second's satellites */
    int n_sat;
    unsigned cycle;             /* counts the seconds published (sat[] changed) */
    int in_view[5], heard[5];   /* GSV: satellites in view, with an SNR; GPS GLONASS Galileo BeiDou QZSS */
    int best_snr, best_snr_now; /* the strongest SNR, dB-Hz, of the last second (and this one) */
    int time_ok;                /* the time and date below are the receiver's */
    int hh, mm, ss;             /* UTC, from RMC */
    int day, month, year;       /* year 2000 + */
    uint32_t rmc_ms;            /* when the last RMC came, task ticks in ms */
    /* counters, for "gps" */
    unsigned lines, bad_sums, overruns, rx_bytes;
    int raw;                    /* log every line it sends ("gps raw on") */
};

extern struct gps_state gps;

void gps_init(void);            /* the GPS task (once, from APP.BIN); it waits for gps_set_on() */
void gps_set_on(int on);        /* switch the receiver on (started) or off (stopped, saved, unpowered) */
int gps_wanted(void);           /* what gps_set_on() last asked */
void gps_grid(char *out);       /* the Maidenhead locator, 6 characters ("FN03ab"); "" without a fix */
int gps_request(const char *cmd);   /* "@cmd" to it from another task; < 0: busy */
void gps_off_wait(uint32_t ms);  /* for the radio's power-off: positioning stopped and saved */
int gps_utc_minutes(void);      /* UTC minutes of the day, < 0 unknown */

#endif
