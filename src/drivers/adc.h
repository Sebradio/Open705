/* The main CPU's A/D converter (adc.c) */
#ifndef ADC_H
#define ADC_H

/* AN@ch (P1_8 + ch), one conversion, 0..1023; any task */
unsigned adc_read(int ch);

#endif
