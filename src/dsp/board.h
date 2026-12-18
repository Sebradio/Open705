/* The hardware around the SHARC (ADSP-21478) on the IC-705's main board,
   as main.c uses it: the clock, the pin routing, the two audio codecs, and
   the SPORTs with their DMA rings. board.c has the details and the
   evidence for each value.

   The data paths, once board_start() has run:

       FPGA -> SPORT4A (DFR_RXIF: the main receiver's IQ)  -> buf_a
       FPGA -> SPORT4B (DFR_WFM: demodulated wide FM)      -> buf_b
       FPGA -> SPORT3A (DFR_SCIF: the band scope's samples) -> buf_sc
       buf_o -> SPORT1A (DAI P12, DAX_DET2) -> the USB codec
       buf_s -> SPORT2B (DAI P13, DAX_DET1) -> the speaker codec
       buf_t -> SPORT6B (DAI P10, DCX_FMT: the ARM's SSIF3): the band
                scope's words in slot 1, 0 in slot 0
       buf_a -> SPORT6A (DAI P05, DCX_LAN)
       buf_x -> SPORT2A (DAI P03, the transmit IF) -> the FPGA
       mic codec (IC251) -> SPORT3B (DAI P19, DAR_MIC1) -> buf_m
       USB codec (IC301) -> SPORT0A (DAI P11, DAR_MIC2) -> buf_u

   Every ring holds NBUF words: 256 frames of two slots (left, right), one
   frame per 48 kHz sample. The DMAs go round for ever; main.c follows
   SPORT4B's index to know how far the input has come, and writes the
   outputs 7/8 of a ring ahead of it (4.7 ms). The loop must keep up with
   the frames on average; one frame may take up to that margin, and
   never more than the ring (5.3 ms), or input frames are lost. The
   digital modes do their heavy work at once: a vocoder decodes a 20 ms
   frame (an AMBE+2 frame: up to 580 000 cycles, 2.4 ms [HW]), and a
   DMR burst's demodulation can come in the same frame (up to 2 ms [HW]).
   Work that takes longer (the band scope's FFT) is done a slice per
   frame.

   The transmit IF (SPORT2A, DAI P03, driven as stock drives it): complex
   baseband from tx.c, 0 while receiving. The microphone (SPORT3B, slot
   1: the codec's right ADC; its left is off, slot 0 reads 0 [HW]) is
   read with buf_sc's lag; its ring and the transmit IF's are shorter
   (data memory is short), lengths that divide NBUF, so index wr or rd of
   the others, masked, is the same frame in them. */

#ifndef BOARD_H
#define BOARD_H

/* A register or word of memory by address. */
#define REG(a) (*(volatile int *)(a))

/* Words per ring: a power of two, so an index wraps with & (NBUF - 1). */
#define NBUF 512
/* buf_p, SPORT5B in: DCR_PLAY, the ARM's SSIF0: its vocoders' sound
   (main.c play_take(), read in step with buf_a) */
extern int buf_p[NBUF];

extern int buf_a[NBUF];         /* SPORT4A in: the main receiver's I, Q */
extern int buf_b[NBUF];         /* SPORT4B in: slot 0 the WFM audio */
extern int buf_sc[NBUF];        /* SPORT3A in: the band scope's I, Q */
extern int buf_o[NBUF];         /* SPORT1A out: the USB codec */
extern int buf_s[NBUF];         /* SPORT2B out: the speaker codec */
/* The transmit IF's ring is half as long (data memory is short): all the
   rings start together and go at one rate, so word wr of the others is
   word wr & (NBUF_X - 1) of this one, and still ahead of its DMA. */
#define NBUF_X (NBUF / 2)
extern int buf_x[NBUF_X];       /* SPORT2A out: the transmit IF, I, Q */
/* The microphone's codec (IC251, DAR_MIC1 on DAI P19 [SM p81]), as
   short a ring: read like buf_sc, a few frames behind rd. */
#define NBUF_M 64
extern int buf_m[NBUF_M];       /* SPORT3B in: the microphone */
/* The USB codec's ADC (IC301, DAR_MIC2 on DAI P11 [SM p81]): its inputs
   are BT_MOD (the Bluetooth headset's microphone) and USB_MOD (the PC's
   sound) [SM p81; which slot is which: open]. Read as buf_m. */
extern int buf_u[NBUF_M];       /* SPORT0A in: Bluetooth / USB audio */
extern int buf_t[NBUF];         /* SPORT6B out: to the ARM (SSIF3) */

/* A DMA descriptor t for the ring buf of n words, chained to itself */
void board_tcb(int *t, int *buf, int n);

/* One codec register write, v = register << 8 | data, to the codec the
   TWI's pins are routed to now (the speaker codec after board_start) */
void board_codec(int v);

extern volatile int twi_err;    /* codec writes that timed out */
extern volatile int twi_last;   /* the last write's TWIIRPTL << 16 | TWIMSTAT */
extern volatile int codec_ak;   /* bit 0 the speaker codec, bit 1 the USB codec: an AK4951 */

/* Everything up to the SPORTs running: the ARM's load ended (P7_7 low),
   the PLL, the routing, both codecs set up, the DMA rings going. P7_7
   stays low: the ARM waits for board_running(). */
void board_start(void);

/* P7_7 high, which tells the ARM the program runs, and the speaker
   amplifier on. */
void board_running(void);

/* Words SPORT4B's DMA has written past buf_b[rd]: a whole frame is there
   when this is 2 or more. SPORT4A runs on the same frame clock and was
   started by the same write, so buf_a[rd] is the same frame. SPORT3A
   starts a few writes later and runs up to a frame behind: main.c reads
   buf_sc a few frames behind rd. */
int board_rx_ready(int rd);

/* n loops of a few cycles */
void delay(int n);
int cycles(void);               /* the core's cycle counter, EMUCLK */

#endif
