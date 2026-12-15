/* The ARM's command words: how they reach the SHARC and are put together.

   The ARM's RSPI3 (DSPCK, DSPCS, DSPR) goes to the SHARC's DPI pins P05,
   P06, P08 (board.c routes them to SPIB). SPIB is set up as the stock
   program does it: a slave, 8-bit frames, MSB first, with a receive DMA.
   So each 32-bit word arrives as 4 bytes in one chip select.

   The DMA writes one byte into each word of buf_c and is chained to
   itself, so it goes round the ring for ever, as the SPORT rings do.
   arm_word() follows the DMA's index and puts the bytes together.

   Keeping in step: the ARM leaves at least 5 us between words, usually
   about 30 us, while a word's 4 bytes come within about 4 us. A part word
   left over for more than two audio frames (42 us) therefore means a
   byte was lost; it is dropped, so the words after it are not shifted.

   Status frames, the other way (docs/ic705/DSP.md, "Status"): the ARM
   polls with 80000000 and, once P7_6 (FLAG2) is high, clocks the frame's
   words out with FFFFFFFF, until a word whose type (top nibble) is 1, 2,
   8, 9 or F. arm_send() does what the stock program does for it [stock,
   seen in the simulator]: SPIB switched to a transmit DMA from a ring of
   40 bytes (the frame, then the filler 10000000), then P7_6 high. The
   ARM sends no command while P7_6 is high. arm_word() then watches for
   the frame's end: once the DMA has fetched the word's 4 bytes and the 5
   it holds ahead of the clock, and SPIB says a transfer is done, the
   receive ring starts again from its first byte, then P7_6 goes low. A
   frame the ARM has not read stays until it does: the ARM reads a
   waiting frame before its next command.

   One word per frame, as the stock program sends them. With frames of
   five words the DMA's count never got past 9 [HW], so the end was not
   seen, P7_6 stayed high and the ARM read the filler after the frame. */

#include "board.h"
#include "arm.h"

#define SPICTLB   0x2800        /* SPIB: control */
#define SPIFLGB   0x2801        /*   slave selects (unused as a slave) */
#define SPISTATB  0x2802        /*   status: bit 0 SPIF, a transfer done */
#define SPIBAUDB  0x2805        /*   clock divider (unused as a slave) */
#define IISPIB    0x2880        /*   DMA index: the next byte's offset */
#define IMSPIB    0x2881        /*   DMA step */
#define CSPIB     0x2882        /*   DMA count */
#define CPSPIB    0x2883        /*   DMA chain pointer */
#define SPIDMACB  0x2884        /*   DMA control */

#define NCMD 64                 /* bytes in the ring: a power of two */
static int buf_c[NCMD];
static int tcb_c[4];            /* CP, C, IM, II, as the SPORTs' TCBs */

#define NTX 40                  /* bytes in the transmit ring, as stock */
static int buf_tx[NTX];         /* one byte per word, as the DMA takes it */
static int tcb_tx[4];
static int tx_n;                /* words in the frame being sent, 0: none */
static int tx_lead;             /* bytes the DMA fetched before any clock */
static int tx_done;             /* the frame count when it looked read, -1 */
static int tx_done_c;           /* and the core's cycle count then */

static int rd;                  /* the next byte in buf_c */
static int word, got;           /* the word being put together, its bytes */
static int last;                /* the frame count at its last byte */
static int stuck_since;         /* the frame count when the FIFO held bytes
                                   (| 1: never 0 then), 0: it did not */
int arm_restarts;               /* receive rings started again (below) */

/* The register values and their order are the stock program's (its
   functions 0x12CD1C, then 0x12CCCC).
   SPICTLB 0x80206: TIMOD = 2 (DMA), SENDZ, MSBF, 8-bit words, clock idle
     low, data sampled on its first edge; bit 19 (RXFLSH) flushes the
     receive buffer while it is set up. Bit 14 (SPIEN) turns it on.
   SPIDMACB 0x82: receive, FIFO flush; then 0x13: receive, enable (bit 0),
     chain (bit 4). */
static void receive(void)
{
  rd = 0;
  got = 0;
  REG(SPICTLB) = 0;
  REG(SPIFLGB) = 0;
  REG(SPICTLB) = 0x80206;
  REG(SPIDMACB) = 0x82;
  REG(SPIBAUDB) = 0;
  REG(SPIFLGB) = 0;
  REG(SPICTLB) = 0x84206;       /* + SPIEN */

  tcb_c[0] = (int)&tcb_c[3];    /* the ring, chained to itself */
  tcb_c[1] = NCMD;
  tcb_c[2] = 1;
  tcb_c[3] = (int)buf_c - 0x80000;
  REG(IISPIB) = tcb_c[3];       /* the first pass from the registers, */
  REG(IMSPIB) = 1;
  REG(CSPIB) = NCMD;
  REG(CPSPIB) = (int)&tcb_c[3]; /* then from the TCB, for ever */
  REG(SPIDMACB) = 0x13;
  REG(SPICTLB) = 0x04206;       /* flushing done */
}

void arm_start(void)
{
  tx_n = 0;                     /* no frame being sent, no FIFO watched */
  stuck_since = 0;
  receive();
}

/* Transmit, as the stock program sets it up (its function 0x12CDB0):
   SPICTLB 0x40202 with the transmit buffer flushed (bit 18, TXFLSH), no
   SENDZ: at the end of the data the last byte goes again; SPIDMACB 0x80
   flushes the DMA FIFO, 0x11 starts it: transmit, chained. */
void arm_send(const int *w, int n)
{
  int k;

  for (k = 0; k < NTX; k++) {
    int v = k < 4 * n ? w[k >> 2] : 0x10000000;         /* the filler */

    buf_tx[k] = (v >> (24 - 8 * (k & 3))) & 0xFF;      /* MSB first */
  }
  REG(SPICTLB) = 0x206;
  REG(SPIFLGB) = 0;
  REG(SPICTLB) = 0x40202;
  REG(SPIDMACB) = 0x80;
  REG(SPIBAUDB) = 0x10;
  REG(SPIFLGB) = 0;
  REG(SPICTLB) = 0x44202;       /* + SPIEN */

  tcb_tx[0] = (int)&tcb_tx[3];  /* the ring, chained to itself */
  tcb_tx[1] = NTX;
  tcb_tx[2] = 1;
  tcb_tx[3] = (int)buf_tx - 0x80000;
  REG(IISPIB) = tcb_tx[3];
  REG(IMSPIB) = 1;
  REG(CPSPIB) = (int)&tcb_tx[3];
  REG(CSPIB) = NTX;
  REG(SPIDMACB) = 0;
  REG(SPIDMACB) = 0x11;
  REG(SPICTLB) = 0x4202;        /* flushing done */
  tx_n = n;
  tx_done = -1;
  /* how far the DMA runs ahead of the clock: what it has fetched before
     the ARM clocks anything: 5 on the radio [HW]. The stock program waits
     for 9 fetched for its one-word frames: the same. */
  delay(200);
  tx_lead = NTX - REG(CSPIB);
  asm("bit set flags 0x10;");   /* P7_6 high: a frame for the ARM */
}

int arm_sending(void)
{
  return tx_n != 0;
}

int arm_word(int now, int *w)
{
  if (tx_n) {
    /* the frame read? Once the ARM has clocked the word's 4 bytes, the
       DMA has fetched 4 + the lead (40 - C). The last byte may still be
       on its way out then: wait one more audio frame (20 us; a byte takes
       1 us) before SPIB is switched back. */
    if (NTX - REG(CSPIB) < 4 * tx_n + tx_lead || !(REG(SPISTATB) & 1))
      return 0;
    if (tx_done < 0) {
      tx_done = now;
      tx_done_c = cycles();
    }
    /* an audio frame later; or 20000 cycles (50 us at 393 MHz) when no
       frames come, so that debugging words are answered even then */
    if (now - tx_done < 1 && cycles() - tx_done_c < 20000)
      return 0;
    receive();
    tx_n = 0;
    asm("bit clr flags 0x10;"); /* P7_6 low: commands welcome again */
    return 0;
  }
  if (got && now - last > 2)
    got = 0;                    /* a part word, too old: a byte was lost */
  /* Bytes held in the DMA's FIFO (SPIDMACB bit 13; clear while the link
     is well) for 1 ms: the ring is out of step, so it starts again, and
     the word in the FIFO is lost (the ARM polls again). [HW, DMR: once in
     about 20 transmissions of 4 s, the FIFO kept the last 3 bytes of
     every word, each word came 3 bytes late (80000000 read as 00000080),
     no poll was answered until the DSP was loaded again. It came with
     polls answered late, while a burst's demodulation and a vocoder
     frame held the loop for 2 ms or more: likely SPIB switched back from
     transmit while the ARM, done waiting, clocked its next word in.] */
  if (REG(SPIDMACB) & 0x2000) {
    if (!stuck_since)
      stuck_since = now | 1;
    else if (now - stuck_since > 48) {
      receive();
      arm_restarts++;
      stuck_since = 0;
      return 0;
    }
  } else {
    stuck_since = 0;
  }
  while ((int)&buf_c[rd] != (REG(IISPIB) | 0x80000)) {
    word = word << 8 | (buf_c[rd] & 0xFF);
    rd = (rd + 1) & (NCMD - 1);
    last = now;
    if (++got == 4) {
      got = 0;
      *w = word;
      return 1;
    }
  }
  return 0;
}
