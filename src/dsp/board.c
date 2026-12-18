/* The hardware around the SHARC: board_start() brings it all up, as the
   stock program does it, step by step (board.h has the data paths).

   Evidence tags: [HW] seen on the user's radio; [stock] the stock SHARC
   program does it (read in its disassembly or run in the simulator).

   The two codecs [HW, stock]:
   - The USB codec (IC301 on the service manual's p81) feeds the radio's
     USB sound card from its right slot [HW: left-only audio gave silence
     on USB]. Reset: FLAG12.
   - The speaker codec (IC251) plays its left slot on the speaker and the
     headphones' left channel, its right slot on their right channel
     (ours; stock leaves the right one silent). Reset: FLAG11. Its
     outputs must be set up for the speaker as the stock program does it
     when bits 9..8 of the ARM's 02 word are 1 (020001A6, as our ARM sends
     it), and FLAG13, the speaker amplifier's enable, must be high. Without
     these two the speaker was silent [HW].
   IC-705s come with two kinds of codec, wired the same way: the
   service manual's AK4951s (I2C address 0x12), or TLV320AIC3x-like ones
   (address 0x18). The stock program has a set-up for each and picks one
   per codec from the FLAG11 and FLAG12 pins read as inputs at its start
   (board_start()): high, an AK4951. On the user's radio both read low,
   TLV320; on a US radio both read high, AK4951 (issue #59) [HW, stock].
   Our stereo headphones (below) are TLV320-only so far: an AK4951 gets
   stock's set-up, the left channel only.

   The devices on the SHARC's own SPI port (chip selects SCS_ADC,
   SCS_DAC, SCS_ATT on p81: the receive ADC, the transmit DAC, the
   attenuator) are rf.c's: the transmit DAC must be powered for any RF
   [HW].

   The FLAGS register (bit 2n+1: FLAGn is an output, bit 2n: its level):
   - FLAG1 = P7_7, the "running" handshake to the ARM
     (docs/ic705/DSP_BOOT.md); FLAG2 = P7_6, high while the DSP has status
     words for the ARM: kept low, this program sends none.
   - FLAG4..14 as the stock program sets them: the codecs' resets (FLAG11,
     FLAG12), power-downs, RF switches, chip selects high; FLAG13 the
     speaker amplifier. */

#include "board.h"

/* IOP registers */
#define PMCTL     0x2000        /* PLL */
#define PMCTL1    0x2001
#define TWIMADDR  0x441C        /* TWI (I2C) master: the device address */
#define TWIMCTL   0x4414        /*   control: start, byte count */
#define TWIIRPTL  0x4420        /*   status: bit 4 MCOM, the write is done */
#define TXTWI8    0x4480        /*   transmit FIFO, a byte */
#define SYSCTL_   0x30024       /* SYSCTL, memory-mapped (kernel.s) */
#define IISP4B    0x0844        /* SPORT4B DMA index: the next word's offset */

int buf_a[NBUF];
int buf_b[NBUF];
int buf_sc[NBUF];
int buf_o[NBUF];
int buf_s[NBUF];
int buf_t[NBUF];
int buf_x[NBUF_X];
int buf_m[NBUF_M];
int buf_u[NBUF_M];

/* SPORT DMA descriptors (TCBs): CP, C, IM, II. CP points at the II word of
   the next TCB, here the TCB itself, so the ring goes round for ever. II
   is an offset from 0x80000; CP a full address. */
static int tcb_a[4], tcb_b[4], tcb_sc[4], tcb_o[4], tcb_s[4], tcb_t[4], tcb_x[4], tcb_m[4], tcb_u[4];
/* SPORT5B <- DCR_PLAY (the ARM's SSIF0): a ring as the input's, read by
   main.c play_take() in step with buf_a. It has to be a DMA: SPORT5B read by the core left
   its receive buffer full, and that slowed the loop to 1/8 of the frame
   rate (main.c). */
int buf_p[NBUF];
static int tcb_p[4];

volatile int twi_err;
volatile int pll_bypass;     /* PLLBP still set after pll_init() */
volatile int twi_last;
/* Which codecs this radio has, read at the start as the stock program
   does (board_start()): bit 0 the speaker codec is an AK4951 (FLAG11 read
   high), bit 1 the USB codec is (FLAG12 high); else TLV320AIC3x-like */
volatile int codec_ak;

/* Set-up tables: (address, value) pairs, run by run_table(). An address
   below 0x10 is not a register but one of these steps: */
#define T_DELAY 0               /* value: delay loops */
#define T_CODEC 1               /* value: register << 8 | data, to the codec */
#define T_END   2
#define T_RST1  3               /* the USB codec out of reset: FLAG12 high */
#define T_RST2  4               /* the speaker codec out of reset: FLAG11 high */
#define T_PLL   5               /* the PLL to 245.76 MHz (pll_init) */
#define T_ONLY  6               /* value: C_ below; the steps up to the next
                                   T_ONLY run only on such a radio */
#define C_ALL     0
#define C_USB_TLV 1             /* the USB codec a TLV320AIC3x-like */
#define C_USB_AK  2             /* the USB codec an AK4951 */
#define C_SPK_TLV 3             /* the speaker codec a TLV320AIC3x-like */
#define C_SPK_AK  4             /* the speaker codec an AK4951 */

/* The PLL, the pin routing, both codecs and the SPORTs' modes: all the
   stock program's values, in its order [stock]. */
static const int init_board[] = {
  /* The PLL first: pll_init() */
  T_PLL, 0,
  PMCTL1, 0x8382D,

  /* DPI routing (SRU2, 0x1C00..): the TWI's pins, SPIB (the ARM's command
     words on DPI P05..P08: it receives them with this routing [HW]) and
     the other DPI signals, as stock */
  0x1C04, 0xD00000,
  0x1C22, 0,
  0x1C20, 0,
  0x1C00, 0x60,
  0x1C20, 0xC000,
  0x1C10, 0x17000,
  0x1C20, 0xC001,
  0x1C10, 0x17016,
  0x1C20, 0x4C001,
  0x1C10, 0x9D7016,
  0x1C21, 0x40,
  0x1C11, 0x700,
  0x1C20, 0x4C001,
  0x1C01, 0xC0,
  0x1C21, 0x40,
  0x1C00, 0x900060,
  0x1C21, 0x40,
  0x1C01, 0xC7,

  /* TWI master: TWIMITR (enable, prescale 20), TWIDIV, FIFO control */
  0x4404, 0x94,
  0x4400, 0x6464,
  0x4428, 0x10,

  /* The USB codec, I2C address 0x18. Out of reset first, as stock does it
     just before writing it: without that pulse it gave no audio at all
     [HW]. Then its TWI pins routed, then its registers. */
  T_RST1, 0,
  0x1C12, 0,
  0x1C22, 0x24,
  0x1C01, 0x00C000C7,
  0x1C11, 0x700,
  0x1C21, 0x25000040,
  0x1C01, 0x16C000C7,
  0x1C12, 0,
  0x1C22, 0x24,
  T_ONLY, C_USB_TLV,
  TWIMADDR, 0x18,
  T_CODEC, 0x070A, T_CODEC, 0x0920, T_CODEC, 0x0E80, T_CODEC, 0x0F00,
  T_CODEC, 0x1000, T_CODEC, 0x1304, T_CODEC, 0x1604, T_CODEC, 0x25E0,
  T_CODEC, 0x2610,
  T_CODEC, 0x2B00, T_CODEC, 0x2C00,     /* DAC volumes: 0 dB */
  T_CODEC, 0x3680, T_CODEC, 0x3A2F, T_CODEC, 0x4780, T_CODEC, 0x480F,
  /* an AK4951 instead, I2C address 0x12: stock's set-up for it, beside
     the one above (its function at 0x1278A1) [stock] */
  T_ONLY, C_USB_AK,
  TWIMADDR, 0x12,
  T_CODEC, 0x0000, T_CODEC, 0x00C7, T_CODEC, 0x0101, T_CODEC, 0x0280,
  T_CODEC, 0x0103, T_CODEC, 0x0300, T_CODEC, 0x0424, T_CODEC, 0x055B,
  T_CODEC, 0x060B, T_CODEC, 0x0700, T_CODEC, 0x0D91, T_CODEC, 0x0E91,
  T_CODEC, 0x1280, T_CODEC, 0x1318, T_CODEC, 0x1418,
  T_ONLY, C_ALL,

  /* The speaker codec: out of reset, its TWI pins, the stock set-up */
  T_RST2, 0,
  0x1C12, 0,
  0x1C22, 0x900024,
  0x1C01, 0x16F000C7,
  0x1C12, 0,
  0x1C22, 0x925024,
  0x1C01, 0x1CF000C7,
  0x1C12, 0,
  0x1C22, 0x925000,
  0x1C11, 0x700,
  0x1C21, 0x40,
  T_ONLY, C_SPK_TLV,
  TWIMADDR, 0x18,
  T_CODEC, 0x0000, T_CODEC, 0x0180, T_CODEC, 0x070A, T_CODEC, 0x0920,
  T_CODEC, 0x0E80, T_CODEC, 0x0F2A, T_CODEC, 0x102A, T_CODEC, 0x1300,
  T_CODEC, 0x1604, T_CODEC, 0x2520, T_CODEC, 0x2610, T_CODEC, 0x2A4C,
  T_CODEC, 0x2B00, T_CODEC, 0x2F80, T_CODEC, 0x3306, T_CODEC, 0x3680,
  T_CODEC, 0x3A06, T_CODEC, 0x3D80, T_CODEC, 0x4106, T_CODEC, 0x4780,
  T_CODEC, 0x4806,
  /* then its outputs for the speaker, as the stock program writes them
     for 02 word bits 9..8 = 1 (its function 0x127AA8); board_running()
     raises FLAG13 afterwards. Its DAC stays at 0 dB: the volume is the AF
     gain on the audio (main.c), as stock. */
  T_CODEC, 0x25A0, T_CODEC, 0x3306, T_CODEC, 0x3A6F, T_CODEC, 0x4106,
  T_CODEC, 0x486F,
  /* ours: the headphones' right channel. Stock leaves it silent: the
     right DAC off (25 A0) and muted (2C 80), HPROUT muted and fed from the
     left DAC. Tried with the 67 test word [HW, 2026-12-18]: the left slot
     plays in the left ear and the speaker (HPLCOM), the right slot only in
     the right ear (HPROUT); the speaker stays on the left. So: the right
     DAC on at 0 dB, HPROUT from it, on and not muted at +6 dB, as stock
     sets HPLCOM (3A 6F), so both ears are as loud. */
  T_CODEC, 0x25E0, T_CODEC, 0x2C00, T_CODEC, 0x3D00, T_CODEC, 0x4080,
  T_CODEC, 0x416F,
  /* an AK4951 instead, I2C address 0x12: stock's set-up for it (its
     function at 0x1276F1), then its outputs for 02 word bits 9..8 = 1 (the
     AK4951 half of 0x127AA8) [stock]. Speaker and microphone tried on
     an AK4951 radio (issue #59) [HW]; the headphones' right channel is
     stock's here (silent), not tried. */
  T_ONLY, C_SPK_AK,
  TWIMADDR, 0x12,
  T_CODEC, 0x0000, T_CODEC, 0x00C3, T_CODEC, 0x0101, T_CODEC, 0x0207,
  T_CODEC, 0x0300, T_CODEC, 0x0404, T_CODEC, 0x055B, T_CODEC, 0x060B,
  T_CODEC, 0x0700, T_CODEC, 0x0D91, T_CODEC, 0x0E91, T_CODEC, 0x1280,
  T_CODEC, 0x1318, T_CODEC, 0x1418, T_CODEC, 0x1B00,
  T_CODEC, 0x00C7, T_CODEC, 0x0101, T_CODEC, 0x0287, T_CODEC, 0x0103,
  T_CODEC, 0x04E4,
  T_ONLY, C_ALL,

  /* DAI routing (SRU): pin drivers off while it changes */
  0x2478, 0, 0x2479, 0, 0x247A, 0, 0x247B, 0,
  0x2430, 0x06318C63, 0x2435, 0x63,       /* every SPORT clock: DAI P04 (BCLK) */
  0x2450, 0x1AD6B5AD, 0x2454, 0x1AD,      /* every frame sync: DAI P14 (FRM) */
  0x2440, 0xA, 0x2441, 0x05012180, 0x2442, 0x207,      /* SPORT data inputs */
  0x2460, 0x61780, 0x2461, 0x2C, 0x2462, 0x2C01680,    /* pins' sources */
  0x2463, 0x19, 0x2464, 0x5C00000,
  /* pin drivers: P02, P03 (the transmit IF: its source is already
     SPORT2A's data, 0x18 in 0x2460), P05, P10, P12, P13 (stock also
     drives P20, DDX_DVI to the DV DSP: not here) */
  0x2478, 0x01001040, 0x2479, 0x01000000, 0x247A, 0x1040,

  /* SPORTs off, then their modes (32-bit I2S, external clock and frame) */
  0x0C00, 0, 0x0C01, 0, 0x0400, 0, 0x0401, 0,
  0x0800, 0, 0x0801, 0, 0x4800, 0, 0x4801, 0,
  0x0404, 0, 0x0804, 0, 0x0817, 0, 0x4817, 0,
  0x0800, 0x004189F0,           /* SPORT4 receive */
  0x0401, 0x004189F0,           /* SPORT3 receive */
  0x0C00, 0x004189F0,           /* SPORT0 receive */
  0x0C01, 0x024189F0,           /* SPORT1 transmit */
  0x0400, 0x024189F0,           /* SPORT2 transmit */
  0x4800, 0x024189F0,           /* SPORT6 transmit */
  0x0801, 0x004189F0,           /* SPORT5 receive (B: DCR_PLAY from the
                                   ARM, experiment) */
  T_END, 0
};

/* After the chain pointers: go. SPEN, SDEN (DMA) and SCHEN (chained) for
   the channels used; one write per SPORT starts its A and B together. */
static const int init_go[] = {
  0x0800, 0x017D89F1,           /* SPORT4 A + B */
  0x0C01, 0x024D89F1,           /* SPORT1 A */
  0x0400, 0x037D89F1,           /* SPORT2 A (the transmit IF) + B */
  0x0401, 0x017D89F1,           /* SPORT3 A (the band scope) + B (the
                                   microphone) */
  0x0C00, 0x004D89F1,           /* SPORT0 A: the USB codec's ADC */
  0x4800, 0x037D89F1,           /* SPORT6 A + B */
  0x0801, 0x017189F0,           /* SPORT5 B only (DCR_PLAY into buf_p):
                                   SPEN_B, SDEN_B, SCHEN_B; A stays off */
  T_END, 0
};

/* The core's cycle counter (EMUCLK, 245.76 MHz [HW]: 5120 cycles an
   audio frame), for timing work on the radio */
int cycles(void)
{
  int c;

  asm volatile ("%0 = emuclk;" : "=d" (c));
  return c;
}

void delay(int n)
{
  volatile int i;

  for (i = 0; i < n; i++)
    ;
}

/* One register write to the codec on the TWI (address already in TWIMADDR):
   v = register << 8 | data. Waits for MCOM with a time-out, counted in
   twi_err; then the stock program's pause. */
void board_codec(int v)
{
  int n;

  REG(0x4428) = 0x11;           /* TWIFIFOCTL: flush the transmit FIFO */
  REG(0x4428) = 0x10;
  REG(TWIIRPTL) = 0xF0;
  REG(TXTWI8) = v >> 8;
  REG(TXTWI8) = v & 0xFF;
  REG(TWIMCTL) = 0x81;          /* MEN, two bytes */
  for (n = 2000000; n > 0; n--)
    if (REG(TWIIRPTL) & 0x10)
      break;
  if (n == 0)
    twi_err++;
  REG(TWIMCTL) = 0x10;          /* STOP, as stock does after every write:
                                   without it the bus stayed busy, SDA
                                   low, and later writes went nowhere
                                   [HW] */
  twi_last = REG(TWIIRPTL) << 16 | (REG(0x4418) & 0xFFFF);   /* TWIMSTAT */
  REG(TWIIRPTL) = 0xF0;         /* clear MCOM, MERR, TXINT, RXINT */
  delay(24000);
}

/* PMCTL's fields (HRM A-8) */
#define PLLM_MASK 0x3F          /* multiplier: fVCO = 2 PLLM CLKIN */
#define PLLD_MASK 0xC0          /* post divider: fCCLK = fVCO / PLLD */
#define PLLD2     0x00
#define PLLD4     0x40
#define INDIV     0x100         /* CLKIN / 2 into the PLL */
#define DIVEN     0x200         /* take the new PLLD (self-clearing) */
#define PLLBP     0x8000        /* bypass: the core at CLKIN */
#define PLLM_RUN  20            /* 2 x 20 x 12.288 = 491.52 MHz VCO */

/* The PLL to 245.76 MHz. CLKIN is 12.288 MHz and the reset ratio
   (CLK_CFG) 32:1, so the program starts at 393 MHz, far over the
   ADSP-21478's 266 MHz, where the core now and then gets an integer
   multiply or a compare wrong [HW].

   The steps are ADI's for anomaly 15000020 ("the documented PLL
   programming sequence is insufficient"), from the ADSP-2147x SPI boot
   kernel in CCES 2.12.1 (SHARC/ldr/479_spi/479_spi.asm, _initPLL):
     1. the post divider to 4 (DIVEN): the core at half speed from here;
     2. INDIV and bypass, 4096 CLKIN cycles for the PLL to lock; out;
     3. the new PLLM, INDIV off, bypass, 4096 cycles; out (VCO / 4);
     4. only then the post divider to 2 (DIVEN): the full 245.76 MHz.
   Stock's steps (and ours until now) kept the divider at 2 all along:
   the steps ran at 393 MHz and left bypass straight to the full speed.
   With some builds (a few instructions more in main() or status.c) the
   PLL then stayed in bypass, PMCTL read back 0x28014: the core at 12.288
   MHz, the program started in 1.67 s instead of 0.24, no sound [HW,
   2026-12-12]. pll_bypass records PLLBP read back at the end (status.c
   DB000068): it must be 0.

   delay(n) takes several cycles a count, so delay(4096) in bypass is more
   than 4096 CLKIN cycles, and delay(16) more than the 15 core cycles a
   divider change needs. */
static void pll_init(void)
{
  int v = REG(PMCTL);

  v = (v & ~PLLD_MASK) | PLLD4 | DIVEN;                  /* 1 */
  REG(PMCTL) = v;
  delay(16);
  v = (v & ~DIVEN) | INDIV | PLLBP;                      /* 2 */
  REG(PMCTL) = v;
  delay(4096);
  v = REG(PMCTL) & ~PLLBP;
  REG(PMCTL) = v;
  delay(16);
  v = (REG(PMCTL) & ~(INDIV | PLLM_MASK)) | PLLM_RUN | PLLBP;   /* 3 */
  REG(PMCTL) = v;
  delay(4096);
  v = REG(PMCTL) & ~PLLBP;
  REG(PMCTL) = v;
  delay(16);
  v = (REG(PMCTL) & ~PLLD_MASK) | PLLD2 | DIVEN;         /* 4 */
  REG(PMCTL) = v;
  delay(16);
  pll_bypass = (REG(PMCTL) & PLLBP) != 0;
}

/* this radio is condition c (C_ above) */
static int is(int c)
{
  int ak = c == C_USB_AK || c == C_SPK_AK;
  int bit = c == C_USB_TLV || c == C_USB_AK ? 2 : 1;

  return c == C_ALL || ((codec_ak & bit) != 0) == ak;
}

static void run_table(const int *t)
{
  int on = 1;

  for (;; t += 2) {
    if (t[0] == T_END)
      return;
    if (t[0] == T_ONLY)
      on = is(t[1]);
    else if (!on)
      continue;
    else if (t[0] == T_DELAY)
      delay(t[1]);
    else if (t[0] == T_CODEC)
      board_codec(t[1]);
    else if (t[0] == T_RST1)
      asm("flags = 0x2babfee8;");
    else if (t[0] == T_RST2)
      asm("flags = 0x2bebfee8;");
    else if (t[0] == T_PLL)
      pll_init();
    else
      REG(t[0]) = t[1];
  }
}

/* A TCB for ring buf, chained to itself. */
void board_tcb(int *t, int *buf, int n)
{
  t[0] = (int)&t[3];
  t[1] = n;
  t[2] = 1;
  t[3] = (int)buf - 0x80000;
}

static void tcb(int *t, int *buf)
{
  board_tcb(t, buf, NBUF);
}

void board_start(void)
{
  /* FLAG1 and FLAG2 outputs, high; then FLAG1 low: P7_7 low, the ARM ends
     the load. [HW] Enabling FLAG1's output and setting it low in one write
     did not move P7_7; high first, then low, does. */
  asm("flags = 0x3c;");
  asm("flags = 0x38;");
  /* Which codecs: FLAG11 and FLAG12 read while still inputs, as the stock
     program reads them before it drives them (its 0x127603: SYSCTL bit 20
     clear and bits 22..21 set, a pause, FLAGS; high: an AK4951) [stock].
     Low on the user's radio (TLV320AIC3x-like); an IC-705 with AK4951s
     had no speaker and no microphone audio before this (issue #59).
     SYSCTL then as it was (stock leaves it). */
  {
    int sysctl = REG(SYSCTL_);
    int f;

    REG(SYSCTL_) = (sysctl & ~(1 << 20)) | 0x600000;
    delay(1000);
    asm volatile ("%0 = flags;" : "=d" (f));
    codec_ak = ((f >> 22) & 1) | ((f >> 24) & 1) << 1;
    REG(SYSCTL_) = sysctl;
  }
  /* Flags 4..14 as the stock program sets them at its start, FLAG1 still
     low, and both codecs held in reset (FLAG11 and FLAG12 low) until the
     table lets each out just before its set-up. */
  asm("flags = 0x2aabfee8;");
  delay(10000);

  run_table(init_board);
  tcb(tcb_a, buf_a);
  tcb(tcb_b, buf_b);
  tcb(tcb_sc, buf_sc);
  tcb(tcb_o, buf_o);
  tcb(tcb_s, buf_s);
  tcb(tcb_t, buf_t);
  board_tcb(tcb_x, buf_x, NBUF_X);
  board_tcb(tcb_m, buf_m, NBUF_M);
  board_tcb(tcb_u, buf_u, NBUF_M);
  board_tcb(tcb_p, buf_p, NBUF);
  /* chain pointers: channel A at the SPORT's base + 0x43 (+ 8 for the odd
     SPORTs), B 4 more */
  REG(0x0843) = (int)&tcb_a[3]; /* SPORT4A <- FPGA main RX */
  REG(0x0847) = (int)&tcb_b[3]; /* SPORT4B <- FPGA WFM */
  REG(0x044B) = (int)&tcb_sc[3]; /* SPORT3A <- FPGA scope (DFR_SCIF) */
  REG(0x044F) = (int)&tcb_m[3]; /* SPORT3B <- the mic's codec (DAR_MIC1) */
  REG(0x0C43) = (int)&tcb_u[3]; /* SPORT0A <- the USB codec (DAR_MIC2) */
  REG(0x0C4B) = (int)&tcb_o[3]; /* SPORT1A -> the USB codec */
  REG(0x0443) = (int)&tcb_x[3]; /* SPORT2A -> the FPGA, the transmit IF */
  REG(0x0447) = (int)&tcb_s[3]; /* SPORT2B -> the speaker codec */
  REG(0x4843) = (int)&tcb_a[3]; /* SPORT6A -> DCX_LAN */
  REG(0x4847) = (int)&tcb_t[3]; /* SPORT6B -> DCX_FMT (ARM SSIF3) */
  REG(0x084F) = (int)&tcb_p[3]; /* SPORT5B <- DCR_PLAY (ARM SSIF0) */
  run_table(init_go);
}

void board_running(void)
{
  /* Flags 4..14 (codec resets, RF switches) as the stock program leaves
     them while receiving, FLAG13 (bit 26) high: the speaker amplifier on,
     and FLAG1 high: P7_7, running. */
  asm("flags = 0x2febfeec;");
}

int board_rx_ready(int rd)
{
  int n = (REG(IISP4B) | 0x80000) - (int)&buf_b[rd];

  return n < 0 ? n + NBUF : n;
}
