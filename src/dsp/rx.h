/* Receive machines: one per kind of reception. main.c owns the hardware
   and the 48 kHz loop, takes the ARM's words and picks the machine; a
   machine turns each input frame into one audio sample.

       wfm.c   WFM: the FPGA's own wide-FM demodulator (SPORT4B)
       ssb.c   USB, LSB, CW, RTTY: from the IQ (SPORT4A)
       am.c    AM: from the IQ
       nfm.c   FM: from the IQ
       armlink.c  the digital voice modes (DMR, ...): the FM discriminator
               to the ARM, which runs their protocols

   The IQ (SPORT4A) [HW, 2026-12-10]: 48 000 complex samples a second,
   centred on the tuned frequency, slot 0 I and slot 1 Q, with the
   spectrum mirrored: a station above the tuned frequency comes at a
   negative frequency (WWV's carrier, 2 kHz below the tuned 10.002 MHz,
   came at +2 kHz). rx_iq() turns a frame into the true baseband sample,
   I - jQ. */

#ifndef RX_H
#define RX_H

/* One 48 kHz frame from the FPGA, as 32-bit words (24 bits, left-
   justified): SPORT4A, the main receiver's IQ, and SPORT4B, the FPGA's
   wide-FM demodulator (slot 0 the audio; slot 1 bursts like the scope's,
   not used: docs/ic705/DSP.md). */
extern int rx_ours;             /* our FPGA's formats (main.c, the 1A word) */

struct rx_frame {
  int i, q;                     /* SPORT4A slots 0, 1 */
  int fm, fm1;                  /* SPORT4B slots 0, 1 */
};

/* What the ARM's words have set (main.c). The passband is in audio
   frequencies: what the listener hears, lo < hi. AM's is about 0 Hz
   (lo = -hi), FM's from its 21 word. */
struct rx_setup {
  int mode;                     /* the 22 word's mode code: RX_USB ... */
  float lo, hi;                 /* the passband, Hz */
  float bfo;                    /* the 11 word: CW pitch, RTTY mark, Hz */
  float agc_s;                  /* the AGC's time constant, s; 0: none */
  float shape;                  /* the filter's: LP_SHARP, LP_SOFT (the 70 word) */
};

/* the 22 word's mode codes (docs/ic705/DSP.md, "Mode") */
#define RX_USB  0x00
#define RX_LSB  0x01
#define RX_CW   0x02
#define RX_CWR  0x03
#define RX_RTTY 0x04
#define RX_RTTYR 0x05
#define RX_AM   0x0A
#define RX_FMN  0x0B
#define RX_FM   0x0C
#define RX_WFM  0x0F
/* Our own codes for the digital voice modes (our ARM program sends them;
   stock's, all below 0x10, do not have these) */
#define RX_DSTAR  0x20
#define RX_DMR    0x21
#define RX_YSF    0x22
#define RX_P25    0x23
#define RX_M17    0x24
#define RX_NXDN48 0x25
#define RX_NXDN96 0x26
#define RX_TETRA  0x27
#define RX_POCSAG 0x28
#define RX_APRS   0x29
#define RX_ACARS  0x2A
#define RX_VDL2   0x2B

struct rx_machine {
  const char *name;
  /* filters' states to zero, and the set-up taken in: at the start and
     whenever the ARM changes the mode, the filter, the BFO or the AGC */
  void (*reset)(const struct rx_setup *s);
  float (*frame)(const struct rx_frame *f);     /* audio, about -1..1 */
  /* the signal's power in the passband, for the S-meter, as a fraction
     of full scale squared */
  float (*power)(void);
};

extern const struct rx_machine rx_wfm;          /* wfm.c */
/* WFM stereo (wfm.c): D, as the sum's level (L = S + D, R = S - D), 0
   with no stereo; whether it is stereo; the ARM's mono request */
float wfm_side(void);
int wfm_stereo(void);
extern int wfm_mono;
extern const struct rx_machine rx_ssb;          /* ssb.c */
extern const struct rx_machine rx_am;           /* am.c */
extern const struct rx_machine rx_nfm;          /* nfm.c */
void nfm_ctcss(int w);          /* 64 01 xxxx: FM RX CTCSS in 0.1 Hz (0 = off) */
int  nfm_ctcss_ok(void);        /* 1 while RX CTCSS tone is detected */
/* the digital voice modes' (RX_DSTAR .. RX_NXDN96): rx_link, armlink.h */

/* A frame's IQ as the baseband sample *x + j *y, full scale 1 */
void rx_iq(const struct rx_frame *f, float *x, float *y);

/* The AGC shared by the machines (agc.c): the gain for level v (an
   amplitude, full scale 1), with a fast attack and a decay of the set-up's
   time constant. agc_reset() before a machine starts. */
void agc_reset(float seconds);
float agc_gain(float v);

#endif
