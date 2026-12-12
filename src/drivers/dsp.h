/* The main DSP (ADSP-21478 SHARC, IC202) and the FPGA (Cyclone 10 LP,
 * IC521) in front of it: configuring the FPGA, booting the SHARC from the
 * image flash, and the RSPI3 word link (docs/ic705/DSP.md). */
#ifndef DSP_H
#define DSP_H

#include <stdint.h>

/* results; the functions return 0 or one of these */
enum {
    DSP_OK = 0,
    DSP_NO_NSTATUS = 1,         /* the FPGA's nSTATUS never came up */
    DSP_NSTATUS_STUCK,          /* nSTATUS did not follow nCONFIG */
    DSP_NO_CONF_DONE,           /* the bitstream went out, CONF_DONE stayed low */
    DSP_SPI_TIMEOUT,            /* an RSPI transfer did not finish */
    DSP_BOOT_TIMEOUT,           /* the SHARC did not finish loading */
    DSP_NOT_RUNNING,            /* the SHARC did not signal "running" */
    DSP_BAD_IMAGE,              /* a block of the image runs past its end */
};

struct dsp_boot_report {
    uint32_t bytes;             /* clocked out of the image flash */
    uint32_t waits;             /* times the SHARC held P7_6 low */
    uint32_t ms;                /* how long it took */
};

/* An image in RAM to send in place of the flash's (the FPGA's bitstream,
 * the SHARC's program, as they are in the flash after their 8-byte tags);
 * a 0 pointer instead of one: from the flash */
struct dsp_image {
    const uint8_t *data;
    uint32_t size;              /* past it the line reads FF, as erased flash */
};

extern uint8_t dsp_fpga_head[16];      /* debugging: first bitstream bytes not FF */
extern uint32_t dsp_fpga_head_at, dsp_fpga_data;
void dsp_pins(void);            /* pins and modules as the stock firmware has them */
int dsp_fpga_config(uint32_t *bytes, const struct dsp_image *img);   /* @bytes: clocked out */
/* P7_5/6/7 changes seen by dsp_boot: pins bit 0 P7_5 (reset), 1 P7_6,
 * 2 P7_7, bit 4 after the run word */
#define DSP_TRACE_MAX 48
struct dsp_trace { uint32_t us, bytes; uint8_t pins; };
extern struct dsp_trace dsp_trace[DSP_TRACE_MAX];
extern int dsp_trace_n;
extern int dsp_boot_spbr, dsp_boot_gap_us;
int dsp_boot(struct dsp_boot_report *r, const struct dsp_image *img);
extern int dsp_from_sd;          /* the last boot that ran: 1 a program from RAM, 0 the flash's */
/* after dsp_start: the SHARC alone with @prog (0 the flash's), its startup
 * words and versions; then radio_restart() */
int dsp_reload(const struct dsp_image *prog);
uint32_t dsp_word(uint32_t w);  /* one word out, the word that came back */
extern int dsp_fast_spbr;        /* RSPI3's divider for the image after the kernel */
int dsp_has_data(void);         /* the SHARC asks to be read (P7_6 high) */
int dsp_wait_data(uint32_t us); /* until P7_6 is high, at most @us; 1 if it came */
int dsp_wait_idle(uint32_t us); /* until P7_6 is low, at most @us; 1 if it fell */
void dsp_pause_us(uint32_t us); /* busy for @us */
int dsp_frame_ends(uint32_t w); /* a word of type 1, 9, 2, 8 or F ends a frame */
uint32_t dsp_read(void);        /* one word in (dsp.c: when that is allowed) */
extern unsigned dsp_stale;      /* frames after which P7_6 stayed high */
int dsp_running(void);          /* P7_7 high */
uint32_t dsp_version(int k);    /* the reply to E000000k (DSP.md, "Versions") */
void dsp_flash_bb(const uint8_t *cmd, int ncmd, int n,
                  uint8_t pins[16][4], uint16_t *idle, uint16_t *selected);
int dsp_flash(const uint8_t *cmd, int ncmd, uint8_t *buf, int n);
const char *dsp_error(int e);

/* The whole start-up (DSP_BOOT.md), with a line of text per step for the
 * screen: Flash, FPGA, SHARC, Tags. @seq changes with every update. */
#define DSP_LINES 4
enum { DSP_WAITING, DSP_BUSY, DSP_GOOD, DSP_BAD };
struct dsp_status {
    volatile uint32_t seq;
    volatile int state[DSP_LINES];
    char line[DSP_LINES][64];
    uint32_t ver[6];                /* the version replies, by k */
};
extern struct dsp_status dsp_status;
int dsp_start(const struct dsp_image *fpga, const struct dsp_image *prog);

#endif
