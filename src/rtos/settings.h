/* A program's own settings, in \IC-705\SETTINGS.BIN and SETTINGS.BAK on the
 * card (settings.c, docs/card.md) */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdint.h>

/* A new field goes at the end, with its default in settings.c */
struct settings {
    uint32_t starts;                    /* times the program started with the card */
    /* the lvgl program's receiver, as it was left */
    uint32_t hz;                        /* the station; 0: none saved */
    uint8_t af, rf, sql;                /* AF gain, RF gain, squelch, 0..255 */
    uint8_t rx_saved;                   /* 1: af, rf and sql hold values */
    uint16_t scope_khz;                 /* the band scope's span, kHz across; 0: none saved */
    uint8_t mode;                       /* the mode with hz: RADIO_* + 1; 0: none saved (WFM) */
    uint8_t band_mode[15];              /* each band key's last mode, RADIO_* + 1; 0 none */
    uint32_t band_hz[15];               /* ... and frequency; 0: the key's default */
    uint8_t scope_fix;                  /* the band scope: 0 CENTER, 1 FIX */
    uint8_t ts_off;                     /* 1: TS off (10 Hz steps); 0: on, as at first */
    uint8_t ts[8];                      /* each mode's TS (RADIO_*): the step's index + 1; 0 default */
    /* the MULTI popup's settings, kept for when transmit is done */
    uint8_t multi_saved;                /* 1: the values below hold values; 0: the defaults */
    uint8_t rf_power, mic_gain;         /* % */
    uint8_t comp;                       /* COMP level 0..10 */
    uint8_t monitor;                    /* % */
    uint8_t key_wpm;                    /* KEY SPEED 6..48 */
    uint8_t tpf;                        /* RTTY TPF: 1 on */
    uint16_t cw_pitch;                  /* Hz, 300..900 */
    /* the digital voice modes */
    uint8_t call_show;                  /* who is calling: app/call_ui.h CALL_SHOW_*, 0 OFF */
    /* the padding at the end of the layout before bt_af (bytes 113..115):
     * files saved then hold whatever it had, so it is not used */
    uint8_t old_padding[3];
    /* the Bluetooth headset's own AF gain, 0..255 (radio_bt_volume) */
    uint8_t bt_af;
    /* bytes 117..119 were the struct's padding after bt_af: files saved
     * then hold whatever it had there, so they are not used */
    uint8_t old_padding2[3];
    uint8_t gps_off;                    /* 1: the GNSS receiver switched off (GPS page) */
    int8_t utc_offset_q;                /* the clock's offset from UTC, quarter hours (-56..56; SET > Time Set) */
    /* bytes 122..123 were padding: files saved then hold whatever it had */
    uint8_t old_padding3[2];
    /* the reference oscillator's trim (radio_ref_trim) + 1, as the
     * calibration against a time station left it (SET > Function > REF
     * Adjust); 0: none saved, the default */
    uint16_t ref_trim;
    /* bytes 126..127 are padding again: a field added later starts at 128 */
    uint8_t scope_expd;                 /* the scope enlarged (EXPD); 0: normal */
    uint8_t scope_view;                 /* ui_scope_show: 0 both, 1 spectrum, 2 waterfall */
    uint8_t charge_off;                 /* 1: no charging while on (charger.c); 0 as stock's default */
    /* byte 131 was padding: files saved then hold whatever it had */
    uint8_t old_padding4[1];
    /* SET > My Station (app/menu_ui.c): who we are on the air; empty or 0
     * is not set, and the modes that need it do not transmit */
    char my_call[9];                    /* D-STAR, M17, YSF: up to 8 characters, NUL-ended */
    char my_note[5];                    /* D-STAR's MY2 (the call sign's note): up to 4 */
    uint32_t dmr_id;                    /* 1 .. 16776415 */
    uint32_t p25_id;                    /* the P25 unit ID, 1 .. 16777215 */
    uint16_t nxdn_id;                   /* 1 .. 65519 */
    uint8_t rds_off;                    /* 1: no RDS line in WFM (SET > Function); files before it: 0, on */
    /* each analog mode's receive filter (RADIO_LSB .. RADIO_WFM; the filter
     * popup): its width, Hz (0: none saved, the mode's default), its twin
     * PBT, Hz, its shape (1 SOFT); files before them: 0, the defaults */
    uint16_t filter_hz[8];
    int16_t filter_pbt1[8], filter_pbt2[8];
    uint8_t filter_soft[8];
    uint8_t comp_on;                    /* COMP (FUNCTION): 1 on; files before it: 0, off */
    /* the CW keyer (MENU > KEYER SET, FUNCTION BK-IN, MULTI BK-IN DELAY;
     * drivers/radio.c radio_key): used once keyer_saved is 1, else the
     * defaults (radio_key's) */
    uint8_t keyer_saved;
    uint8_t key_type;                   /* 0 ELEC-KEY, 1 BUG-KEY, 2 STRAIGHT */
    uint8_t key_reverse;                /* 1: the paddle reversed */
    uint8_t key_iambic_a;               /* 1: Iambic A, 0 B */
    uint8_t key_ratio;                  /* the dash, dots x 10: 28..45 */
    uint8_t key_rise;                   /* the rise time, ms: 2, 4, 6, 8 */
    uint8_t key_side;                   /* the side tone's level, 0..100 % */
    uint8_t key_bkin;                   /* 1: BK-IN (semi break-in) */
    uint8_t key_delay;                  /* BK-IN's delay, dots x 10: 20..130 */
    uint8_t batt_bars;                  /* the status bar's battery: 1 four bars, 0 the percentage */
    /* Display, Audio, TETRA, Scan, MPAD (all 0-safe defaults for older SETTINGS.BIN) */
    uint8_t bl_manual;                  /* 0 auto backlight, 1 manual */
    uint8_t bl_level;                   /* manual backlight 0..100 % (0 -> 60% default) */
    uint8_t audio_out;                  /* 0 auto, 1 speaker, 2 BT, 3 both */
    uint8_t wfm_mono;                   /* 0 stereo, 1 mono */
    uint8_t tetra_dmo;                  /* 0 TMO+DMO, 1 DMO-only */
    uint8_t tetra_nofollow;             /* 0 call follow ON, 1 OFF */
    uint8_t scan_resume;                /* 0: 2s, 1: 5s, 2: Hold */
    int8_t  scan_sq_db;                 /* 0: default (-30 dB), else dB over S9 (-54..+20) */
    uint32_t mpad_hz[5];                /* 5-slot Memo Pad frequencies (0 = empty) */
    uint8_t mpad_mode[5];               /* RADIO_* + 1 (0 = empty) */
    uint8_t mpad_next;                  /* next Memo Pad write index 0..4 */
    uint8_t band_pre[29];               /* P.AMP/ATT per band record 0..28 (0=default, 1..4=pre+1) */
    uint8_t smeter_style;               /* 0 Icom bar, 1 TS-990S Ivory, 2 Amber, 3 Night */
    uint8_t smeter_needle;              /* 0 Black+Red, 1 Black, 2 Red */
    /* VFO repeater shift & digital TX parameters (all 0-safe defaults) */
    uint8_t vfo_dup;                    /* 0 OFF, 1 DUP-, 2 DUP+ */
    uint8_t dmr_tx_cc;                  /* 0 -> default 1, else CC + 1 (1..16) */
    uint8_t dmr_tx_priv;                /* 0 group call, 1 private call */
    uint8_t ysf_tx_dgid;                /* 0..99 (DG-ID) */
    uint32_t vfo_dup_hz;                /* 0 -> band default, else offset in Hz */
    uint32_t dmr_tx_tg;                 /* 0 -> default 91, else 1..16777215 */
    uint16_t p25_tx_tg;                 /* 0 -> default 1, else 1..65535 */
    uint16_t p25_tx_nac;                /* 0 -> default 0x293, else 1..0xFFF */
    uint16_t nxdn_tx_tg;                /* 0 -> default 1, else 1..65535 */
    uint8_t nxdn_tx_ran;                /* 0 -> default 1, else RAN + 1 (1..64) */
    uint8_t m17_tx_can;                 /* 0..15 */
    uint8_t dmr_tx_ts;                  /* 0 -> TS1, 1 -> TS2 (VFO repeater timeslot) */
    /* FM CTCSS, per-band VFO offsets, and Scope/Waterfall settings (all 0-safe defaults) */
    uint8_t fm_ctcss_mode;              /* 0 OFF, 1 TX, 2 RX, 3 TX+RX */
    uint16_t fm_ctcss_hz;               /* 0 -> 885 (88.5 Hz), else 670..2541 in 0.1 Hz */
    uint32_t vfo_dup_vhf_hz;            /* 0 -> 600000 Hz (2m VHF) */
    uint32_t vfo_dup_uhf_hz;            /* 0 -> 7600000 Hz (70cm UHF) */
    uint8_t scope_wf_pal;               /* 0 Icom Blue, 1 Fire, 2 Rainbow, 3 Green, 4 Amber, 5 Mono */
    uint8_t scope_spec_col;             /* 0 Icom Grey, 1 Cyan, 2 Green, 3 Amber, 4 Blue, 5 White */
    uint8_t scope_spec_line;            /* 0 Filled, 1 Line only */
    uint8_t scope_peak_off;             /* 0 Peak Hold ON, 1 OFF */
    uint8_t scope_wf_speed;             /* 0 Fast, 1 Mid, 2 Slow */
    int8_t  scope_ref_db;               /* -20..+20 dB (0 default) */
    uint8_t scope_wf_ratio;             /* 0 50/50, 1 30/70 (Big WF), 2 70/30 (Big Spec) */
};

/* the remote task, once the card is open: the newer good file, or the
 * defaults; counts this start */
void settings_load(void);
/* the settings into the older file; 0 or an E_ code. When the program
 * stops (switching off, "boot"), from the task that owns the card or with
 * the others stopped. */
int settings_save(void);
void settings_get(struct settings *s);  /* any task */
/* any task; a change is saved SAVE_DELAY_MS after the last one
 * (settings_poll), and when the program stops */
void settings_set(const struct settings *s);
/* the remote task, between transfers: a change left alone that long
 * goes to the card */
void settings_poll(void);
#define SETTINGS_SAVE_DELAY_MS 5000
void settings_info(void);               /* a line for "info" */

#endif
