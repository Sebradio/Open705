/* The command line over the network (netcon.c): TCP port NETCON_PORT,
 * one client at a time, an optional password. The Wi-Fi task calls
 * netcon_config, netcon_poll, netcon_stop and netcon_lost; the console
 * reads and writes through netcon_link (remote_add_link). */
#ifndef NETCON_H
#define NETCON_H

#include <stdint.h>
#include "wifi.h"

#define NETCON_PORT 7050

struct remote_link;
extern const struct remote_link netcon_link;

void netcon_config(int on, const char *pass);   /* CONSOLE, CONSOLE_PASSWORD */
int netcon_poll(int have_ip);           /* 1 if data moved: call again soon */
void netcon_stop(void);                 /* the sockets closed, the client told all */
void netcon_lost(void);                 /* the module stopped: its sockets are gone */
int netcon_listening(void);
uint32_t netcon_client(void);           /* the client's address, once in; 0 none */

#endif
