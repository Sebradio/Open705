/* The Wi-Fi module's network processor: its power, and the SimpleLink
 * host driver's port (nwp.c). The Wi-Fi task (wifi.c) only. */
#ifndef NWP_H
#define NWP_H

void nwp_power(int on);                 /* the module's supply and reset, as stock */
void nwp_poll(void);                    /* while idle: the NWP's messages, the driver's work */
int nwp_irq_line(void);                 /* the IRQ line now (for the console) */

#endif
