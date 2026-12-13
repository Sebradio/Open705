/* The Wi-Fi module's network processor: its power, and the SimpleLink
 * host driver's port (nwp.c). The Wi-Fi task (wifi.c) only. */
#ifndef NWP_H
#define NWP_H

#include <stdint.h>

void nwp_power(int on);                 /* the module's supply and reset, as stock */
void nwp_poll(void);                    /* while idle: the NWP's messages, the driver's work */
int nwp_irq_line(void);                 /* the IRQ line now (for the console) */
void nwp_wait(uint32_t ms);             /* the Wi-Fi task: asleep until the NWP or nwp_wake */
void nwp_wake(void);                    /* any task: the Wi-Fi task has work */

#endif
