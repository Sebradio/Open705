/* What BOOT.BIN offers code it calls with "go" (code sent with "load"):
 *
 *   int f(const struct boot_api *api, uint32_t magic)
 *
 * with magic == BOOT_API_MAGIC. The code runs on BOOT.BIN's stack, inside
 * the command; what it returns is printed. While it runs nothing serves the
 * USB port unless it calls api->poll() now and then; api->write() sends to
 * the port.
 *
 * APP.BIN gets none of this: BOOT.BIN stops USB and hands the radio over
 * (src/boot/main.c). */
#ifndef BOOTAPI_H
#define BOOTAPI_H

#include <stdint.h>

#define BOOT_API_MAGIC 0x42374349u      /* "IC7B" */

struct boot_api {
    uint32_t magic;                     /* BOOT_API_MAGIC */
    uint32_t version;                   /* 2 */
    void (*poll)(void);                 /* the USB port and its command line */
    void (*stop)(void);                 /* USB off */
    int (*write)(const void *p, int n); /* to the USB port; bytes taken */
};

#endif
