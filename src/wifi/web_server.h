/* The web page's server (web.c), for the Wi-Fi task: netcon_poll serves it
 * with port 7050, in the same sl_Select. */
#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <ti/drivers/net/wifi/simplelink.h>
#include "web.h"

void web_config(const char *pass);      /* CONSOLE_PASSWORD */
void web_open(void);                    /* the server socket, if not yet */
int web_send(void);                     /* 1 if output is left that the NWP would not take */
void web_fds(SlFdSet_t *rd, int *nfds); /* the sockets to wait on */
void web_reads(SlFdSet_t *rd);          /* those sl_Select found; 0: all, without waiting */
void web_stop(void);                    /* the sockets closed */
void web_lost(void);                    /* the module stopped: its sockets are gone */

#endif
