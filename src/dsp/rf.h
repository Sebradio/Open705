/* The receiver's RF gain: a step attenuator and a 30 dB pad in front of
   the receiver, set from the ARM's RF gain word. rf.c has the details. */

#ifndef RF_H
#define RF_H

/* The SHARC's SPI port set up as the stock program sets it, and the gain
   at its top (no attenuation). */
void rf_start(void);

/* The RF gain word 23 00 vv 03: vv = 255 the most gain, 0 the least. */
void rf_gain(int w);

/* The ARM's 00 word: its transmit (23) and receive (22) bits switch the
   ADC, the transmit DAC and FLAG4/5 as stock does. */
void rf_txrx(int w);

/* Ours, debugging: the word 6E aa aa vv writes vv to the receive ADC's
   (AD9266) register aaaa, then 0xFF = 1 so it takes effect. For the
   FPGA's work: its test patterns (register 0x0D) show the bit order. */
void rf_adc(int w);

/* Ours, debugging: the word 6D 00 aa vv writes vv to the transmit DAC's
   (AD9706) register aa: 6D000001 turns it on while receiving, 6D00000F
   off again. For the FPGA's work: its bit order (PLAN.md, step 12). The
   next 00 word's transmit or receive edge writes register 0 again. */
void rf_dac(int w);

/* Ours, debugging: the word 6C bbbbbb sends three bytes to the DAC as
   they are, the first highest: for a serial port whose format (DATADIR,
   LNGINS) is not known (docs/fpga/PLAN.md, step 12). */
void rf_dac3(int w);
/* ours, debugging: 6B d n iiii, a register read back (rf.c) */
void rf_read(int w);

#endif
