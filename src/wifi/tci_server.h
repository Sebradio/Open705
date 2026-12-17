/* The TCI server (tci_server.c): TCI (tci.h) on TCP port TCI_PORT, for at
 * most TCI_CLIENTS programs at once, receive only. It runs while TCI=ON in
 * WIFI.TXT and the network console (CONSOLE) is on, as the web page does;
 * netcon_poll serves it in the same sl_Select. TCI has no password: anyone
 * on the network can tune the radio and hear it, so it is off unless asked
 * for. */
#ifndef TCI_SERVER_H
#define TCI_SERVER_H

#include <ti/drivers/net/wifi/simplelink.h>

#define TCI_CLIENTS 2

void tci_server_config(int on);         /* TCI in WIFI.TXT */
void tci_server_open(void);             /* the server socket, if on and not yet */
int tci_server_send(void);              /* 1 if output is left that the NWP would not take */
void tci_server_fds(SlFdSet_t *rd, int *nfds);
void tci_server_reads(SlFdSet_t *rd);   /* those sl_Select found; 0: all, without waiting */
void tci_server_stop(void);             /* the sockets closed */
void tci_server_lost(void);             /* the module stopped: its sockets are gone */
int tci_server_clients(void);           /* connected (any task: for the wifi command) */
int tci_server_listeners(void);         /* of them, taking the audio */
int tci_server_listening(void);

#endif
