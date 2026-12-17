/* Wi-Fi: the module joins a network as a station (wifi.c), and serves the
 * command line on TCP port 7050 (netcon.c).
 *
 * What the user set is in \IC-705\WIFI.TXT on the card, a text file to
 * edit on a PC as well:
 *
 *     WLAN=ON
 *     SSID=MyHome
 *     PASSWORD=secret
 *     CONSOLE=ON
 *     CONSOLE_PASSWORD=
 *     NAME=IC705
 *     POWER_SAVE=OFF
 *
 * WLAN is ON or OFF, PASSWORD empty for an open network. CONSOLE (ON if
 * the line is missing) serves the command line on the network, asking
 * for CONSOLE_PASSWORD first unless it is empty. NAME (IC705 if missing)
 * is the radio's name on the network: NAME.local (mDNS) finds it.
 * POWER_SAVE (OFF if missing) lets the module sleep between the AP's
 * beacons: less current, but slower, and NAME.local is not found. The radio
 * rewrites the file when they are changed on it (SET > WLAN Set). The
 * Wi-Fi module's own flash is never written: no profile, no policy, no
 * role is saved there, so stock's Wi-Fi settings stay as they were. */
#ifndef WIFI_H
#define WIFI_H

#include <stdint.h>

#define WIFI_FILE       "WIFI.TXT"
#define WIFI_SSID_MAX   32
#define WIFI_PASS_MAX   63
#define WIFI_NAME_MAX   32
#define WIFI_NAME       "IC705"         /* NAME's default */
#define WIFI_SCAN_MAX   20

enum wifi_state {
    WIFI_OFF,           /* switched off */
    WIFI_STARTING,      /* the module powering up */
    WIFI_NO_SSID,       /* on, no network chosen */
    WIFI_CONNECTING,    /* joining the network */
    WIFI_NO_IP,         /* joined, waiting for DHCP */
    WIFI_CONNECTED,     /* joined, with an address */
    WIFI_FAILED,        /* the module did not start; see msg */
};

struct wifi_net {                       /* a scan's network */
    char ssid[WIFI_SSID_MAX + 1];
    int8_t rssi;                        /* dBm */
    uint8_t secure;                     /* 1: needs a password */
    uint8_t channel;
};

/* what the Wi-Fi task shows; any task reads it (wifi_status) */
struct wifi_status {
    int on;                             /* the switch */
    enum wifi_state state;
    char ssid[WIFI_SSID_MAX + 1];       /* the network chosen */
    int have_pass;                      /* a password is set */
    int rssi;                           /* dBm while joined; 0 unknown */
    uint32_t ip, gateway, dns;          /* host order, 0: none */
    uint8_t mac[6];
    int have_mac;
    char version[40];                   /* the NWP's, once started */
    char msg[64];                       /* the last thing worth saying */
    int scanning;
    int scan_n;                         /* -1 no scan yet */
    struct wifi_net scan[WIFI_SCAN_MAX];
    int console_on;                     /* CONSOLE */
    int console_has_pass;               /* CONSOLE_PASSWORD set */
    char name[WIFI_NAME_MAX + 1];       /* NAME: NAME.local */
    int power_save;                     /* POWER_SAVE */
    int console_listening;              /* the server socket is open */
    uint32_t console_client;            /* the client's address, host order; 0 none */
    int tci_on;                         /* TCI (wifi/tci_server.h) */
    int tci_listening, tci_clients;
    uint32_t changes;                   /* counts every change: the page redraws on one */
};

void wifi_init(void);                   /* main: the task */
void wifi_status(struct wifi_status *s);        /* any task: a copy */

/* any task: asks; the Wi-Fi task does it, and the card gets the change */
void wifi_set_on(int on);
void wifi_set_network(const char *ssid, const char *pass);     /* and joins it */
void wifi_scan(void);
int wifi_scanning(void);                /* a scan asked for or under way */
int wifi_scan_possible(void);           /* the module running or starting */
void wifi_set_console(int on, const char *pass);    /* pass 0: kept */
void wifi_set_power_save(int on);
void wifi_set_tci(int on);

/* the remote task, the card's owner */
void wifi_file_load(void);              /* once the card is open */
void wifi_file_poll(void);              /* a change on the radio into the file */

void wifi_off_wait(uint32_t ms);        /* switching off: the module stopped, as stock */
void wifi_leave_wait(uint32_t ms);      /* "boot", "restart": stopped, left powered */

/* the console's "wifi" (ui_cmd.c) */
void wifi_say_status(void);

#endif
