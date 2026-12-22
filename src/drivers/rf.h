/* The RF path: the port-6 serial chain (frames, DACs) and the receive-path
 * switches (rf.c) */
#ifndef RF_H
#define RF_H

#include <stdint.h>

enum { RF_FRAME40, RF_FRAME24, RF_DAC1, RF_DAC2 };

void rf_pins(void);                     /* port 6 chain and P3_13..15 as outputs */
void rf_dac_setup(void);                /* DAC 1 & DAC 2 power-on / output-enable codes */
void rf_init(void);                     /* the power-on set-up: relays reset, DAC set-up words */
void rf_rx_path(int vrxs, int urxs);    /* RXS high, VRXS / URXS as given */
void rf_frame(int which, const uint8_t *b);     /* RF_FRAME40: 5 bytes, RF_FRAME24: 3 */
void rf_dac(int which, int channel, uint8_t value);     /* RF_DAC1 / RF_DAC2 */

#endif
