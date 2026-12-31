#ifndef MODES_FT8_H
#define MODES_FT8_H

#include <stdint.h>
#include "modes.h"
#include "ft_dxcc.h"

#define FT8_MAX_MSGS  96
#define FT8_MAX_LOG   48

/* Operating automation level (matches reference project Manual / Semi / Auto) */
enum {
    FT_AUTO_MANUEL = 0,
    FT_AUTO_SEMI   = 1,
    FT_AUTO_AUTO   = 2
};

/* Auto-caller selection order */
enum {
    FT_SORT_FIRST  = 0,
    FT_SORT_STRONG = 1,
    FT_SORT_NEAR   = 2,
    FT_SORT_DX     = 3
};

/* QSO exchange stage */
enum {
    FT_STAGE_IDLE     = 0,
    FT_STAGE_CQ       = 1,
    FT_STAGE_GRID     = 2,  /* <THEIR> <MY> <GRID> */
    FT_STAGE_REPORT   = 3,  /* <THEIR> <MY> -10 */
    FT_STAGE_R_REPORT = 4,  /* <THEIR> <MY> R-10 */
    FT_STAGE_RR73     = 5,  /* <THEIR> <MY> RR73 */
    FT_STAGE_73       = 6   /* <THEIR> <MY> 73 */
};

struct ft8_rx_row {
    uint32_t seq;
    uint32_t slot;
    int16_t  snr;
    uint16_t freq_hz;
    uint8_t  is_ft4;
    uint8_t  is_cq;
    uint8_t  is_to_me;
    uint8_t  worked;
    int16_t  dist_km;       /* -1 if unknown */
    char     text[44];
    char     call[16];
    char     grid[8];
    struct ft_dxcc_hit dxcc;
};

struct ft8_log_entry {
    char     date[10];      /* YYYYMMDD */
    char     time[8];       /* HHMMSS */
    char     call[16];
    char     grid[8];
    char     mode[6];       /* FT8 or FT4 */
    uint32_t freq_hz;
    int16_t  rst_sent;
    int16_t  rst_rcvd;
};

struct ft8_state_snap {
    uint8_t  active;        /* 1 when FT8/FT4 overlay is active on RADIO_USB */
    uint8_t  is_ft4;
    uint8_t  slot_parity;   /* 0 = A (even), 1 = B (odd) */
    uint8_t  auto_mode;     /* FT_AUTO_MANUEL / SEMI / AUTO */
    uint8_t  sort_order;    /* FT_SORT_* */
    uint8_t  max_tries;     /* 1..12 (default 6) */
    uint8_t  tries;         /* current attempt count */
    uint8_t  cq_only;       /* 1 = filter CQ only */
    uint8_t  use_gps_time;  /* 1 = GPS, 0 = manual/internal clock */
    uint8_t  tx_armed;
    uint8_t  transmitting;
    uint8_t  stage;
    uint8_t  utc_valid;
    uint8_t  utc_hh, utc_mm, utc_ss;
    uint16_t utc_ms;
    uint16_t tx_hz;         /* 300..2700 Hz */
    uint8_t  follow_rx_hz;  /* 1 = TX on target's RX frequency, 0 = fixed tx_hz */
    uint32_t cur_slot;
    uint16_t slot_pct;      /* 0..1000 */
    uint16_t slot_rem_ds;   /* remaining deciseconds (e.g. 140 -> 14.0s) */
    uint16_t audio_age_ms;  /* ms since last RX audio callback */
    uint32_t rx_total;
    uint32_t tx_total;
    char     my_call[16];
    char     my_grid[8];
    char     target_call[16];
    char     target_grid[8];
    int16_t  target_snr;
    int16_t  rcvd_snr;
    char     tx_msg[44];
    char     last_rx_msg[44];
};

extern const struct dv_mode dv_ft8;

/* Lifecycle & Option 1 USB panel activation */
void ft8_set_active(int on, int is_ft4);
int  ft8_is_active(void);

/* Controls */
void ft8_set_protocol(int is_ft4);
void ft8_set_slot_parity(int parity);
void ft8_set_tx_hz(uint16_t hz);
void ft8_set_follow_hz(int follow);
void ft8_set_auto_mode(int mode);
void ft8_set_sort_order(int order);
void ft8_set_max_tries(int tries);
void ft8_set_cq_only(int cq_only);
void ft8_set_clock_gps(int use_gps);
void ft8_set_manual_utc(int hh, int mm, int ss);
void ft8_set_station(const char *call, const char *grid);

/* QSO actions */
void ft8_call_or_stop(int selected_msg_idx);
void ft8_select_row(int msg_idx);
void ft8_set_stage(int stage);
void ft8_stop(void);
void ft8_clear_list(void);

/* Periodic tick & SD card persistence (\IC-705\FT8.CFG and \IC-705\FTLOG.ADI) */
void ft8_ui_tick(void);
void ft8_card_poll(void);

/* Read snapshots */
void ft8_get_state(struct ft8_state_snap *out);
int  ft8_get_rows(struct ft8_rx_row *out, int max_n, int cq_only);
int  ft8_get_logs(struct ft8_log_entry *out, int max_n);

/* Test hook: force decode of accumulated waterfall */
void ft8_force_decode_slot(uint32_t slot);
void ft8_diag_str(char *out, int size);

#endif
