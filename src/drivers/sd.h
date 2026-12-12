/* sd.c: the SD card on SDHI0, polled PIO. Functions return 0 or an E_ code. */
#ifndef SD_H
#define SD_H

#include <stdint.h>

void sd_board_on(void);                 /* slot power, module clock, pins */
int sd_card_present(void);
int sd_init(void);
int sd_read(uint32_t sector, uint32_t count, void *buffer);   /* buffer 4-byte aligned */
int sd_write(uint32_t sector, uint32_t count, const void *buffer);
int sd_is_sdhc(void);
void sd_adopt(void);                    /* SDHI0 as hook left it */
void sd_stop(void);                     /* the controller back into reset */

#endif
