/* The receiver's RF gain.

   The ARM sends the RF gain knob as the word 23 00 vv 03 (vv = 255: the
   most gain, 0: the least). The stock program answers it with two parts
   of the receive path, as seen running it in the simulator with vv swept
   from 255 to 0 [stock, observed]:

   - a 6-bit step attenuator in 0.5 dB steps (0..31.5 dB) on the SHARC's
     own SPI port: one byte, the attenuation in 0.5 dB, then a pulse on
     FLAG9 (its latch; SCS_ATT on the service manual's p81);
   - a fixed pad of 30 dB, switched in by FLAG10 high and FLAG5 low, and
     out by FLAG10 low and FLAG5 high (the state at the start).

   Its total attenuation, in 0.5 dB, is (255 - vv) * 123 / 255, rounded
   down: 0 at vv = 255, 61.5 dB at vv = 0. Up to 59 (29.5 dB) only the
   attenuator takes it; from 60 on the pad is in, and the attenuator takes
   the rest (total - 60). This reproduces every byte the stock program
   sent for the 45 values tried. It writes only on a change: we do too.

   FLAGS bits: FLAGn's level is bit 2n (board.c). */

#include "board.h"
#include "rf.h"

/* IOP registers: the SHARC's SPI port */
#define SPICTL  0x1000
#define SPIFLG  0x1001
#define SPISTAT 0x1002          /* bit 0 SPIF: done; bit 3 TXS: TXSPI full */
#define TXSPI   0x1003
#define RXSPI   0x1004
#define SPIBAUD 0x1005

/* As stock: master, 8-bit words, MSB first, a transfer started by each
   TXSPI write, no hardware chip select (the FLAGs are the selects).
   SPIBAUD 10: the clock at the peripheral clock / 20, about 6 MHz. */
#define SPI_ON  0x5205
#define SPI_OFF 0x1205

#define PAD_STEPS 60            /* the pad, in 0.5 dB steps: 30 dB */

static int att = -1;            /* the attenuator's byte, -1: not sent yet */
static int pad = -1;            /* the pad: 1 in, 0 out, -1: not set yet */

/* volatile int, for tools/sharc/test_dsp_boot.py */
volatile int rf_word;           /* the last RF gain word, 0: none yet */

static void pad_in(int in)
{
  /* in the stock program's order: FLAG10 first, then FLAG5 */
  if (in) {
    asm("bit set flags 0x100000;");     /* FLAG10 high */
    asm("bit clr flags 0x400;");        /* FLAG5 low */
  } else {
    asm("bit clr flags 0x100000;");     /* FLAG10 low */
    asm("bit set flags 0x400;");        /* FLAG5 high */
  }
  pad = in;
}

/* One byte to the attenuator, then latched by a pulse on FLAG9. */
static void att_write(int v)
{
  int n;

  REG(TXSPI) = v;
  for (n = 10000; n > 0 && (REG(SPISTAT) & 0x08); n--)
    ;                           /* the byte has left TXSPI */
  for (n = 10000; n > 0 && !(REG(SPISTAT) & 0x01); n--)
    ;                           /* and is shifted out */
  delay(100);                   /* the last bit's clock, to be safe */
  asm("bit set flags 0x40000;");        /* FLAG9: latch */
  delay(10);
  asm("bit clr flags 0x40000;");
  att = v;
}

/* ------------------------------------------------------------ the other
   devices on the SPI port

   Besides the attenuator, the stock program writes three devices on the
   same port, each with its own chip select (a FLAG, low while selected);
   seen running it in the simulator with the ARM's words [stock, observed]:
   - FLAG7: the receive ADC. Three bytes a write, a register's address (16
     bits) then its value; 0xFF = 1 makes what was written take effect.
     Register 8 (the power mode) is 1 while transmitting, 0 receiving.
   - FLAG6: the transmit DAC. Two bytes, address and value; register 0 is
     1 while transmitting, 0x0F (powered down) receiving.
   - FLAG8: four bytes, three writes at start-up only (03 04 00 00,
     03 18 00 00, 03 08 00 00); what the device is is not known.
   At the 00 word's transmit bit (23) stock also raises FLAG4 and drops
   FLAG5, and undoes both when the receive bit (22) comes back. */

static void cs(int dev, int low)
{
  if (dev == 6) {
    if (low) asm("bit clr flags 0x1000;"); else asm("bit set flags 0x1000;");
  } else if (dev == 7) {
    if (low) asm("bit clr flags 0x4000;"); else asm("bit set flags 0x4000;");
  } else {
    if (low) asm("bit clr flags 0x10000;"); else asm("bit set flags 0x10000;");
  }
}

static void spi_byte(int v)
{
  int n;

  REG(TXSPI) = v & 0xFF;
  for (n = 10000; n > 0 && (REG(SPISTAT) & 0x08); n--)
    ;
  for (n = 10000; n > 0 && !(REG(SPISTAT) & 0x01); n--)
    ;
  delay(100);
}

/* @n bytes of @v, the highest first, to device @dev (6, 7 or 8) */
static void dev_write(int dev, int v, int n)
{
  cs(dev, 1);
  delay(20);
  while (n-- > 0)
    spi_byte(v >> (8 * n));
  delay(20);
  cs(dev, 0);
  delay(20);
}

/* the receive ADC's set-up, as stock writes it after the ARM's run word */
static const int adc_init[] = {
  0x000800, 0x000901, 0x000B00, 0x000D00, 0x001000, 0x001481, 0x001500,
  0x001600, 0x001700, 0x002A01, 0x010101, 0x00FF01,
};

static void devices_start(void)
{
  int i;

  att = -1;
  pad = -1;
  dev_write(8, 0x03040000, 4);
  dev_write(8, 0x03180000, 4);
  dev_write(8, 0x03080000, 4);
  /* Clean standby -> active cycle so the receive ADC always recovers after a short power-off */
  dev_write(7, 0x000801, 3);
  dev_write(7, 0x00FF01, 3);
  delay(20000);
  for (i = 0; i < (int)(sizeof adc_init / sizeof adc_init[0]); i++)
    dev_write(7, adc_init[i], 3);
  dev_write(6, 0x0001, 2);
  dev_write(6, 0x0200, 2);
  dev_write(6, 0x000F, 2);      /* receiving: the DAC down (stock: at the first TX off) */
}

static int rx_bit = 1, tx_bit;  /* the 00 word's bits 22 and 23 as last seen */

void rf_txrx(int w)
{
  int rx = (w >> 22) & 1, tx = (w >> 23) & 1;

  if (rx_bit && !rx) {          /* receive off: the ADC to standby */
    dev_write(7, 0x000801, 3);
    dev_write(7, 0x00FF01, 3);
  }
  if (!tx_bit && tx) {          /* transmit on */
    asm("bit set flags 0x100;");        /* FLAG4 high */
    asm("bit clr flags 0x400;");        /* FLAG5 low */
    dev_write(6, 0x0001, 2);    /* the DAC on */
  }
  if (tx_bit && !tx)            /* transmit off: the DAC down */
    dev_write(6, 0x000F, 2);
  if (!rx_bit && rx) {          /* receive on: the ADC back, FLAG4, the pad */
    dev_write(7, 0x000800, 3);
    dev_write(7, 0x00FF01, 3);
    asm("bit clr flags 0x100;");        /* FLAG4 low */
    pad_in(pad > 0);            /* FLAG5 back (high unless the pad is in) */
    att_write(att < 0 ? 0 : att);
  }
  rx_bit = rx, tx_bit = tx;
}

void rf_adc(int w)
{
  dev_write(7, w & 0xFFFFFF, 3);        /* address aaaa, value vv */
  dev_write(7, 0x00FF01, 3);            /* take effect */
}

void rf_dac(int w)
{
  dev_write(6, w & 0xFFFF, 2);          /* instruction aa (a write), value vv */
}

void rf_dac3(int w)
{
  dev_write(6, w & 0xFFFFFF, 3);        /* three bytes as they are */
}

/* ours, debugging: a register read back from the ADC (dev 7) or the DAC
   (dev 6), to tell whether the SPI reaches them (docs/fpga/PLAN.md, step
   12). Word 6B d n iiii: n bytes (1 or 2) of instruction iiii, then one
   byte read. Both parts have a three-wire port (SDIO): for the byte read
   the SHARC's MOSI (DPI P01) is made an input, and our FPGA's trx.sv hands
   SDIO (or a line of bank 2, word 20) back on the SHARC's MISO (DPI P02,
   C9). Slow (SPIBAUD 100, about 600 kHz), for the FPGA to turn the line
   round. The answer: rf_rd, the byte + dev << 20 + 0x10000, read with
   DB000070 (status.c). Known values: the ADC's chip ID (8001) 0x78; the
   DAC's version (8D) 0x0D, once its register 0 has SDIODIR (0081). */
volatile int rf_rd;

void rf_read(int w)
{
  int dev = (w >> 20) & 0xF, n = (w >> 16) & 0xF, pben, v, i;

  REG(SPICTL) = SPI_OFF;
  REG(SPIBAUD) = 100;
  REG(SPICTL) = SPI_ON;
  cs(dev, 1);
  delay(200);
  while (n-- > 0)
    spi_byte(w >> (8 * n));
  for (i = 0; i < 4; i++)
    v = REG(RXSPI);             /* empty it: a full RXSPI takes nothing new */
  pben = REG(0x1C20);           /* DPI_PBEN0: P01's enable is bits 5..0 */
  REG(0x1C20) = pben & ~0x3F;   /* MOSI an input */
  delay(200);
  REG(TXSPI) = 0;
  for (i = 10000; i > 0 && !(REG(SPISTAT) & 0x01); i--)
    ;
  delay(2000);
  v = REG(RXSPI) & 0xFF;
  REG(0x1C20) = pben;
  cs(dev, 0);
  delay(200);
  REG(SPICTL) = SPI_OFF;
  REG(SPIBAUD) = 10;
  REG(SPICTL) = SPI_ON;
  rf_rd = v | dev << 20 | 0x10000;
}

void rf_start(void)
{
  REG(SPICTL) = SPI_OFF;
  REG(SPIFLG) = 0;
  REG(SPIBAUD) = 10;
  REG(SPIFLG) = 0;
  REG(SPICTL) = SPI_ON;
  devices_start();
  rf_gain(0x2300FF03);          /* the most gain until the ARM says */
  rf_word = 0;
}

void rf_gain(int w)
{
  int v = (w >> 8) & 0xFF;
  int steps = (255 - v) * 123 / 255;    /* total attenuation, 0.5 dB */
  int in = steps >= PAD_STEPS;

  rf_word = w;
  if (in)
    steps -= PAD_STEPS;
  if (in != pad)
    pad_in(in);
  if (steps != att)
    att_write(steps);
}
