/* The digital modes on the ARM: what each mode gives the task that runs
 * them (app/voc_cmd.c), which has the VFP.
 *
 * The SHARC is their modem's front end only (src/dsp/armlink.h): it sends
 * the FM discriminator at LINK_RATE while receiving and the transmit
 * audio at LINK_AUDIO_RATE while transmitting, and FM-modulates the
 * frequency the mode gives back at LINK_RATE. Every mode uses the same
 * rates (radio.c's 73 word, LINK_WORD): 24 kHz is 5 samples a symbol at
 * 4800 symbols a second (M17, DMR, P25, YSF, NXDN96, D-STAR's 4800 bits)
 * and 10 at 2400 (NXDN48), whole samples, from 48 kHz a factor of 2; the
 * audio 8 kHz, the vocoders' rate. */
#ifndef MODES_H
#define MODES_H
#include <stdint.h>

#define LINK_RATE       24000
#define LINK_AUDIO_RATE 8000
#define LINK_TX_PER     (LINK_RATE / LINK_AUDIO_RATE)   /* frequency samples an audio sample */
#define LINK_WORD       0x73020602u     /* the SHARC's rates: 48000 / 2, / 6, / 2 */
#define LINK_STEP       (48000 / LINK_RATE)             /* play_tx_put()'s step */
/* the discriminator: 5 units a Hz (OpenDMR's scale, dvfront.c's);
 * the transmitter's frequency: int16 full scale LINK_DEV_FULL Hz */
#define LINK_DISC_PER_HZ 5
#define LINK_DEV_FULL   4000.0f

struct dv_mode {
    const char *name;
    void (*rx_start)(void);
    void (*rx_samples)(const int16_t *x, int n);        /* the discriminator */
    void (*tx_start)(void);
    /* a sample of the transmit audio (Q15) in; LINK_TX_PER of the
     * frequency out. Returns 0 once all is sent after tx_stop() (the
     * carrier only from then on), else 1 */
    int (*tx_sample)(int16_t mic, int16_t out[LINK_TX_PER]);
    /* the transmission to end, as the mode's protocol ends one: the audio
     * from now on not used, what is encoded sent, the frame (or the
     * superframe, P25's LDU pair) finished with silence, the terminator */
    void (*tx_stop)(void);
};

/* A voice frame received, to the vocoder (codec as drivers/call_rx.h's
 * CI_FRAME: 1 AMBE+2, 2 D-STAR's AMBE, 3 IMBE, 4 Codec 2: 8 bytes, then
 * 1 to play it, 0 silence) */
extern void (*dv_voice)(int codec, const uint8_t *b, int n);
extern void (*dv_pcm)(const int16_t *pcm, int n);

extern const struct dv_mode dv_m17;     /* m17.c */
extern const struct dv_mode dv_dmr;     /* dmr.c */
extern const struct dv_mode dv_p25;     /* p25.c */
extern const struct dv_mode dv_ysf;     /* ysf.c */
extern const struct dv_mode dv_nxdn48;  /* nxdn.c */
extern const struct dv_mode dv_nxdn96;
extern const struct dv_mode dv_dstar;   /* dstar.c */
extern const struct dv_mode dv_tetra;    /* tetra.c */
extern const struct dv_mode dv_pocsag;   /* pocsag.c */
extern const struct dv_mode dv_aprs;     /* aprs.c */
extern const struct dv_mode dv_acars;    /* acars.c */
extern const struct dv_mode dv_vdl2;     /* vdl2.c */
extern const struct dv_mode dv_ft8;      /* ft8.c */

#endif
