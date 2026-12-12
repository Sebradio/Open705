/* power.c: the POWER key, the POWER LED, switching off. */
#ifndef POWER_H
#define POWER_H

void power_init(void);                  /* the key's input buffer */
int power_key(void);                    /* 1 while POWER is held */
void power_led(int on);                 /* steady on while a program runs */
/* Off as the stock firmware does it: waits for POWER to be let go, then the
 * LCD, the SD slot and the rails off, the CPU into deep standby. Only POWER
 * wakes it again, through the hook. Anything else (USB) the caller stops
 * first. */
void __attribute__((noreturn)) power_off(void);

#endif
