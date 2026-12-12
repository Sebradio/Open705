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

#endif
