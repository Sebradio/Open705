/* Receiving: DSP words, RF path and sub-CPU frequency together (radio.c) */
#ifndef RADIO_H
#define RADIO_H

#include <stdint.h>

/* the modes, in the order of the MODE screen: its page 1, the stock ones,
 * then page 2, the digital voice modes (ours: src/modes on the ARM, our
 * DSP program their front end): DV is D-STAR, NXDN48 NXDN-N (4800 bit/s), NXDN96 NXDN
 * (9600 bit/s) */
enum { RADIO_LSB, RADIO_USB, RADIO_CW, RADIO_CWR, RADIO_RTTY, RADIO_AM, RADIO_FM, RADIO_WFM,
       RADIO_DV, RADIO_DMR, RADIO_YSF, RADIO_P25, RADIO_M17, RADIO_NXDN48, RADIO_NXDN96,
       RADIO_TETRA, RADIO_POCSAG, RADIO_APRS, RADIO_ACARS, RADIO_VDL2, RADIO_MODES };

/* a digital voice mode: received through FM's front end, demodulated and
 * decoded by our DSP program */
#define RADIO_MODE_DV(m) ((m) >= RADIO_DV && (m) < RADIO_MODES)

/* P.AMP / ATT on HF, in the order the stock P.AMP key steps through them */
enum { RADIO_PAMP1, RADIO_PAMP2, RADIO_PAMP_OFF, RADIO_ATT, RADIO_PREAMPS };
enum { RADIO_AGC_FAST, RADIO_AGC_MID, RADIO_AGC_SLOW };
/* for radio_func_ok() */
enum { RADIO_FUNC_PREAMP, RADIO_FUNC_NB, RADIO_FUNC_NR, RADIO_FUNC_NOTCH, RADIO_FUNC_AGC,
       RADIO_FUNC_FILTER };

/* Repeater duplex modes (VFO and memory channels) */
enum { RADIO_DUP_OFF = 0, RADIO_DUP_MINUS = 1, RADIO_DUP_PLUS = 2, RADIO_DUP_SPLIT = 3 };

struct radio_state {
    volatile uint32_t hz;               /* tuned frequency as shown, 0 before the first radio_set() */
    volatile int rx;                    /* the receiver is set up */
    volatile int mode;                  /* RADIO_LSB .. RADIO_NXDN96 */
    volatile int band;                  /* the stock band record 0..28 the front end is on; -1 none */
    volatile int volume;                /* AF gain 0..255 */
    volatile int bt_volume;             /* the Bluetooth headset's AF gain 0..255 */
    volatile int rf_gain;              /* RF gain 0..255, 255 full */
    volatile int filter;                /* the filter's width, Hz; -1 none (WFM) */
    volatile int agc;                   /* RADIO_AGC_FAST .. SLOW */
    volatile int preamp;                /* RADIO_PAMP1 .. RADIO_ATT */
    volatile int nb, nr, notch;         /* as chosen; the modes without them leave them out */
    /* squelch 0..255, as the stock firmware's SQL byte; kept here, the DSP
     * gets no word for it (radio.c, radio_sql) */
    volatile int sql;
    /* from the DSP's status words (radio_poll), once the receiver is up */
    volatile int smeter;                /* S-meter, 0..0x3FF (0x100 about S9); -1 none yet */
    volatile int stereo;                /* WFM: our DSP has the stereo pilot */
    volatile int ovf;                   /* the ADC overloads (type 9) */
    volatile int squelch_open;          /* the audio is on (radio.c, squelch()) */
    volatile int scope_khz;             /* the band scope's span, kHz across; 0 none */
    volatile int scope_fix;             /* 0 CENTER: on the station; 1 FIX: moves by spans */
    volatile uint32_t scope_centre;     /* the window's centre, Hz */
    volatile uint32_t scope_lo, scope_hi;   /* FIX: edges set by hand (SPAN popup), Hz; 0: by spans */
    volatile int rit_on, rit;           /* RIT, and its offset in Hz: the receiver at hz + rit */
    volatile int dup;                   /* RADIO_DUP_OFF .. RADIO_DUP_SPLIT */
    volatile uint32_t dup_offset_hz;    /* repeater shift in Hz (DUP- / DUP+) */
    volatile uint32_t split_tx_hz;      /* explicit TX frequency for SPLIT memory (Hz) */
    volatile uint16_t ctcss_tx_hz;      /* FM TX CTCSS in 0.1 Hz (0 = OFF, 670..2541) */
    volatile uint16_t ctcss_rx_hz;      /* FM RX CTCSS in 0.1 Hz (0 = OFF, 670..2541) */
    volatile int ctcss_rx_ok;           /* 1 while SHARC detects RX CTCSS tone */
};
extern struct radio_state radio;

/* the S-meter field @m (radio.smeter) as stock's S value for the band the
 * receiver is on: 0 S0, 8191 S9, 16383 S9+60 dB (the radio's calibration) */
int radio_smeter_scaled(int m);
int radio_smeter_db(int m);             /* @m in dB over S9, -54 (S0) .. +60, as stock draws it */
void radio_init(void);                  /* after dsp_start(): the stock firmware's next words */
/* @hz in @mode (radio_mode_ok); -1 if the radio cannot. From the task that
 * owns RSPI3; other tasks use radio_request(). */
int radio_set(uint32_t hz, int mode);
/* after the SHARC was booted with another image: radio_set() with every
 * DSP word again; RSPI3 task */
int radio_restart(uint32_t hz, int mode);
int radio_tune(uint32_t hz);            /* radio_set() in the mode it is in */
uint32_t radio_rx_hz(uint32_t hz);      /* where the receiver is for the station @hz (RIT) */
uint32_t radio_tx_hz(void);             /* effective TX frequency (DUP- / DUP+ / SPLIT) */
uint32_t radio_default_offset(uint32_t hz); /* sensible repeater offset for band */
void radio_set_dup(int dup, uint32_t offset_hz, uint32_t split_tx_hz);
void radio_set_ctcss(uint16_t tx_d10, uint16_t rx_d10); /* FM CTCSS in 0.1 Hz (any task) */
#define RADIO_RIT_MAX 9990              /* +-9.99 kHz, as stock */
#define RADIO_RIT_NONE 0x7FFFFFFF       /* radio_want_rit: nothing asked */
void radio_rit(int on, int hz);         /* RIT on/off (-1: as it is), the offset; RSPI3 task */
int radio_can_tune(uint32_t hz);        /* a frequency the receiver covers */
int radio_mode_ok(int mode, uint32_t hz);
void radio_volume(int v);               /* AF gain 0..255 */
/* The headset's own AF gain 0..255, as stock's (the word 52 80 80 vv;
 * stock's default 0x33). Stock's AF knob turns it instead of the AF gain
 * while the headset alone has the audio (radio_af_is_bt). */
void radio_bt_volume(int v);
int radio_af_is_bt(void);               /* 1: the AF knob is the headset's (any task) */
void radio_rf_gain(int v);              /* RF gain 0..255 */
/* from the task that owns RSPI3; other tasks: the radio_want_ below */
/* The receive filter, each mode its own (radio.c, "the receive filter") */
#define RADIO_FILTERS 5                 /* a mode's presets at most (SSB) */
struct radio_filter {
    uint16_t hz;                        /* the width */
    int16_t pbt1, pbt2;                 /* the twin PBT, Hz (SSB, CW, RTTY) */
    uint8_t soft;                       /* the shape: 0 SHARP, 1 SOFT */
};
struct radio_filter_range {
    int min_hz, max_hz, step_hz;        /* the width; step 0: the presets only (FM, DV) */
    int pbt_max, pbt_step;              /* each PBT, +-; 0: none (AM, FM, DV) */
    int shape;                          /* 1: SHARP / SOFT can be chosen (our DSP) */
    int presets;                        /* their number, widest first */
    uint16_t preset[RADIO_FILTERS];     /* Hz */
};
int radio_filter_range(int mode, struct radio_filter_range *r);    /* 0: no filter (WFM) */
int radio_filter_get(int mode, struct radio_filter *f);            /* as it is; 0: none */
/* kept for @mode, within its range; sent if the radio is in @mode (any task) */
void radio_filter_put(int mode, const struct radio_filter *f);
/* the passband @f gives in @mode, audio Hz (AM, FM: about the carrier) */
int radio_filter_edges(int mode, const struct radio_filter *f, int *lo, int *hi);
void radio_agc(int a);                  /* RADIO_AGC_FAST .. SLOW, kept per mode */
void radio_preamp(int p);               /* HF: PAMP1..ATT; V/UHF: PAMP1 (ON) / OFF */
void radio_preamp_restore(const uint8_t pre[29]);
void radio_preamp_snapshot(uint8_t out[29]);
int  radio_band_is_vuhf(void);          /* 1 on VHF/UHF (bands 25..28) */
void radio_funcs(int nb, int nr, int notch);    /* 0 off, 1 on, -1 as it is */
int radio_func_ok(int func, int mode);  /* RADIO_FUNC_* there, on the band it is on */
void radio_sub_apply(void);             /* from the task that owns the sub-CPU link */
void radio_sub_resend(void);            /* the frequency to FP_* again (a new FPGA) */

/* what other tasks ask for; radio_poll() (the RSPI3 owner) does it */
extern volatile uint32_t radio_want_hz;
extern volatile int radio_want_mode;    /* -1: the mode it is in */
extern volatile unsigned radio_want_seq;
void radio_request(uint32_t hz, int mode);  /* any task; -1: keep the mode */
extern volatile int radio_want_volume;
extern volatile int radio_want_bt_volume;
extern volatile int radio_audio_out;
extern volatile int radio_sub_readings;    /* 0 auto, 1 speaker, 2 BT headset, 3 both */
extern volatile int radio_want_rf_gain;
extern volatile int radio_want_scope_khz;   /* the band scope's span, kHz across */
extern volatile uint32_t radio_want_scope_lo, radio_want_scope_hi;  /* FIX edges by hand */
extern volatile int radio_want_scope_fix;   /* 0 CENTER, 1 FIX; -1 nothing asked */
extern volatile int radio_want_rit_on;      /* 0/1; -1 nothing asked */
extern volatile int radio_want_rit;         /* the offset, Hz; RADIO_RIT_NONE nothing asked */
/* taken by radio_poll() once, then -1 again */
extern volatile int radio_want_filter, radio_want_agc, radio_want_preamp;
extern volatile int radio_want_nb, radio_want_nr, radio_want_notch;
/* ours: 1 has the DSP send the carrier's IQ for the reference calibration
 * (src/dsp/fcal.c; scope_rx.h SCOPE_TAG_FCAL_*), 0 stops it */
extern volatile int radio_want_fcal;
/* ours: 1 has the DSP send the receive audio at 16 kHz for the web page
 * (src/dsp/armlink.h, the 7F word; scope_rx.h SCOPE_TAG_AUDIO), 0 stops it */
extern volatile int radio_want_audio;
/* ours: 1 streams 8 kHz mic audio to ARM with 0W RF (65 word) for MMDVM TX */
extern volatile int radio_want_net_mic;
/* 1 while scanner is sweeping (keeps speaker muted between hits, zero crackle) */
extern volatile int radio_scan_mute;
/* 1 while MMDVM/network mode owns audio and PTT (RF completely isolated) */
extern volatile int radio_rf_isolated;
/* when non-NULL (MMDVM mode active), physical PTT calls this instead of keying RF PA */
extern void (*volatile radio_net_tx_hook)(int on);
/* every 10 ms or so: the requests above, the DSP's status words (the
 * S-meter), the squelch */
void radio_poll(void);
void radio_sub2_send(void);           /* sub-CPU register 2, if it changed (any task) */
int radio_rx_led(void);                /* 1: the RX LED on (squelch open, or a digital call) */

/* Transmit (radio.c, "transmit"): radio_want_tx = seconds (at most 30) to
 * transmit, 0 to stop; radio_poll() carries it out. radio_want_dsp_flash
 * = 1 boots the SHARC from its flash (stock's program, which makes the
 * transmit signal; ours does not yet). radio_tx_power: RF POWER, percent,
 * through the radio's power table to the drive (DAC 1 channel 0);
 * radio_tx_drive, when 0..FF, the drive by hand instead (-1: from the
 * power). */
extern volatile int radio_want_tx, radio_want_dsp_flash;
/* radio_hold = 1: radio_poll() stops using the DSP link (once a
 * transmission is over) and sets radio_held, so that the remote task may
 * reconfigure the FPGA ("fpga", remote/dsp_cmd.c); 0: it goes on. */
extern volatile int radio_hold, radio_held;
/* A digital mode's transmission ends with its protocol's terminator, made
 * after the PTT is let go (modes/, the voc task: app/voc_cmd.c).
 * radio_tx_hold: set by the mode's task while it transmits. When the
 * transmission is to end (the PTT let go, its time up) and it is set,
 * radio.c sets radio_tx_end and keeps the transmitter on until the task
 * clears radio_tx_hold (all sent), TX_TAIL_MAX_MS at most. */
extern volatile int radio_tx_hold, radio_tx_end, radio_tx_finished;
/* 1 while DMR repeater CSBK 0x38 wake-up / CACH lock handshake is running (hides TX/RX flicker) */
extern volatile int radio_tx_waking;
/* DMR repeater TX hooks (registered by voc_cmd.c; NULL in BOOT.BIN) */
struct radio_dmr_repeater_ops {
    void     (*set_mode)(int rep_mode);         /* 0 simplex, 1 TDMA voice, 2 CSBK 0x38 wakeup */
    int      (*downlink_ok)(uint32_t max_age_ms, int min_run);
    int      (*bs_cc)(void);                    /* observed BS colour code, or -1 */
    int      (*tx_cc)(void);                    /* configured TX colour code 0..15 */
    uint32_t (*slot_wait_ticks)(void);          /* exact ticks until synchronized TX key-up */
};
extern const struct radio_dmr_repeater_ops *radio_dmr_rep;
extern int radio_tx_drive, radio_tx_power;
extern int radio_tx_level;              /* byte 2 of the FM "58" word (stock 0x64) */
/* MIC GAIN, percent (stock's default 50): byte 0 of the "58" word, 0..255,
 * sent at the start of each transmission and when it changes meanwhile
 * [VM, 2026-12-12: 30 % 4D, 50 % 80, 76 % C2]. The headset's microphone
 * too: stock has no gain of its own for it. */
extern volatile int radio_mic_gain;
/* COMP, SSB's speech compressor (our DSP's): on, and its level 0..10 */
extern volatile int radio_comp_on, radio_comp_level;
/* The CW keyer (radio.c key words, our DSP's dsp/keyer.c): its settings,
 * sent when they change; wpm KEY SPEED, pitch CW PITCH (also the
 * receiver's BFO in CW) */
struct radio_keyer {
    int type;                           /* 0 ELEC-KEY, 1 BUG-KEY, 2 STRAIGHT */
    int reverse;                        /* the paddle reversed */
    int iambic_a;                       /* 1 Iambic A, 0 B */
    int ratio10;                        /* the dash, dots x 10 (28..45) */
    int rise_ms;                        /* 2..8 */
    int side;                           /* the side tone's level, 0..100 % */
    int bkin;                           /* BK-IN: the paddle starts the transmitter */
    int delay10;                        /* BK-IN's delay, dots x 10 (20..130) */
    int wpm, pitch;
};
extern struct radio_keyer radio_key;
extern volatile int radio_key_paddle;   /* the paddle now: bit 0 dot, bit 1 dash */
/* WFM in mono only, though the station is stereo (our DSP; the 66 word) */
extern int radio_wfm_mono;
/* headphones in the [SP] jack (the sub-CPU's EXTSPK): the speaker is off */
int radio_phones(void);
/* the radio task, every 2 ms: the KEY jack read, to the DSP; BK-IN */
void radio_key_poll(void);
/* the PA's bias, DAC 2 ch 0, 1: -1 the radio's calibration (radio.c),
 * 0..FF this instead */
extern int radio_tx_fidv, radio_tx_didv;
/* the meters: Po in mW from FORL on a band (-1: no calibration), the
 * drain current in mA from IDL */
int radio_tx_po_mw(int band, int forl);
int radio_tx_id_ma(int idl);
/* |reflection| x 1023 from FORL and REFL (-1: no calibration), SWR x 10
 * from it (999: total), the ALC meter in % of its scale (-1: unknown) */
int radio_tx_gamma(int band, int forl, int refl);
int radio_tx_swr_x10(int gamma);
int radio_tx_alc_pct(int band, int alcl);
/* the supply, mV (-1 until read): AN7 */
extern volatile int radio_vd_mv;
/* by hand, for the console: a sub-CPU command (fb XX) and a register
 * write (fc REG VAL), sent by radio_sub_apply(); -1 when done */
extern volatile int radio_sub_cmd, radio_sub_reg, radio_sub_val;
struct radio_tx_state {
    volatile int on;                    /* transmitting */
    volatile uint32_t tx_hz;            /* actual TX frequency (with DUP/SPLIT) */
    volatile int tx_band;               /* band record used for TX */
    uint32_t t0, until, ms;             /* ticks: started, ends; ms: the last one's length */
    uint32_t p3;                        /* RXS, VRXS, URXS as they were */
    uint8_t fidv, didv;                 /* the PA's bias used */
    uint8_t drive;                      /* the drive used (lowered by the protection) */
    uint32_t ms_on;                     /* polls since it started (the protection's) */
    volatile int now[3], max[3], idle[3];   /* FORL, REFL, IDL: now, highest, before */
    volatile int alcl, alcl_max, alcl_min;  /* the sub-CPU's ALC reading: last, highest, lowest */
    volatile int comp_db10;             /* COMP's meter from our DSP, dB x 10; -1 none */
    volatile int key_hold;              /* BK-IN: 1 the keyer still sending, 0 done; -1 not heard */
    uint16_t an_rx[8], an_tx[8];        /* every ADC input before, during (last) */
    uint8_t sub_rx[24], sub_tx[24];     /* the sub-CPU's readings (its block from 0x20) before, at the end */
};
extern struct radio_tx_state radio_tx;
/* read the DSP's status words (S-meter, squelch); 0 by default, see radio.c */
extern volatile int radio_status_on;
/* the last status words, for the console: radio_words_n counts them all */
#define RADIO_WORDS 8
extern uint32_t radio_words[RADIO_WORDS];
extern unsigned radio_words_n;
/* how the status link went, for the console */
struct radio_link_stats {
    unsigned polls;                     /* 80000000 sent */
    unsigned silent;                    /* ... and P7_6 did not rise */
    unsigned waited;                    /* a command found P7_6 high */
};
extern struct radio_link_stats radio_link;
/* the squelch level 0..255, from any task; radio_poll() applies it */
void radio_sql(int v);
/* the band scope's span, kHz across (from the task that owns RSPI3) */
void radio_scope_span(int khz);
void radio_scope_fix(int fix);          /* CENTER (0) or FIX (1); the RSPI3 task */
/* the window's centre for a station at @hz, with the span and mode now */
uint32_t radio_scope_centre(uint32_t hz);
extern int radio_fpga_ours;              /* our FPGA runs (remote/dsp_cmd.c "fpga sharc") */
int radio_scope_max_khz(void);           /* the widest span now */
/* the app: what @mode would send that is not set ("MY CALL"), 0 nothing;
 * a transmission is refused then, and counted for the screen's note */
extern const char *(*radio_tx_check)(int mode);
extern volatile const char *radio_tx_refused;
extern volatile int radio_tx_refused_band;  /* 1: radio_tx_refused is the whole reason */
extern volatile unsigned radio_tx_refusals;
/* 1 if a transmission asked for now would start: a transmit path at the
 * frequency, the battery not empty (or DC), who we are set (radio_tx_check) */
int radio_tx_possible(void);
/* a transmission the PA's protection ended (too much current; a high SWR
 * only folds the power back): why ("PA 3.5 A"), and a count for the
 * screen's note (radio.c tx_protect) */
extern volatile const char *radio_tx_tripped;
extern volatile unsigned radio_tx_trips;
/* while the protection holds the power under RF POWER's: why, and the
 * SWR x 10 (-1 none) and the PA's current (mA) at the last poll */
enum { RADIO_FOLD_NONE, RADIO_FOLD_SWR, RADIO_FOLD_CURRENT };
extern volatile int radio_tx_fold, radio_tx_fold_swr, radio_tx_fold_ma;
/* the SWR x 10 while transmitting, -1 when there is none to give */
extern volatile int radio_tx_swr;

/* the reference oscillator's trim, 0..0x1FF (radio.c, REFV) */
extern int radio_ref;
void radio_ref_trim(int v);
/* quietly re-enable DAC 1 & DAC 2 setup codes and re-latch RX front-end (dsp_task only) */
void radio_rf_refresh(void);

/* Option 1 USB-D FT8/FT4 digital audio stream over RADIO_USB */
extern volatile int radio_ft8_on;
void radio_ft8_usb_enable(int on);

#endif
