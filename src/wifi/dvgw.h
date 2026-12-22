/* Wi-Fi Digital Voice Gateway (RX + 0W RF Network TX):
 * All Pi-Star modes: DMR (BM/FreeDMR/ADN/TGIF), YSF, D-STAR (DCS/XLX & DPlus REF),
 * M17, P25, NXDN. Catalog of up to 128 gateways stored in \IC-705\DVGW.TXT. */
#ifndef DVGW_H
#define DVGW_H

#include <stdint.h>

#define DVGW_MAX       128
#define DVGW_LH_MAX    4
#define DVGW_NAME_LEN  20
#define DVGW_HOST_LEN  44
#define DVGW_PASS_LEN  24
#define DVGW_FILE      "DVGW.TXT"

enum dvgw_proto {
    DVGW_M17  = 0,                      /* M17 Reflectors (UDP 17000/17100, Codec 2) */
    DVGW_YSF  = 1,                      /* YSF / C4FM Reflectors (UDP 42000, AMBE+2) */
    DVGW_DCS  = 2,                      /* D-STAR DCS / XLX (UDP 30051, D-STAR AMBE) */
    DVGW_DMR  = 3,                      /* DMR Homebrew MMDVM (UDP 62031, AMBE+2) */
    DVGW_REF  = 4,                      /* D-STAR DPlus REF (UDP 20001, D-STAR AMBE) */
    DVGW_P25  = 5,                      /* P25 Reflectors (UDP 41000, IMBE) */
    DVGW_NXDN = 6,                      /* NXDN Reflectors (UDP 41400, AMBE+2) */
};

/* Mode filter groups for the dissociated RESEAU tabs */
enum dvgw_group {
    DVGW_GRP_DMR = 0,
    DVGW_GRP_YSF,
    DVGW_GRP_DSTAR,                     /* DCS + XLX + REF */
    DVGW_GRP_M17,
    DVGW_GRP_P25,
    DVGW_GRP_NXDN,
    DVGW_GRP_COUNT
};

enum dvgw_state {
    DVGW_OFF = 0,
    DVGW_WAIT_WIFI,
    DVGW_RESOLVING,
    DVGW_CONNECTING,
    DVGW_CONNECTED,
    DVGW_ERROR,
};

struct dvgw_entry {
    uint8_t proto;                      /* enum dvgw_proto */
    char name[DVGW_NAME_LEN];
    char host[DVGW_HOST_LEN];
    uint16_t port;
    char module;                        /* 'A'..'Z' for M17 / DCS / XLX / REF */
    uint32_t tg;                        /* Talkgroup for DMR / P25 / NXDN (0 = all) */
    char pass[DVGW_PASS_LEN];           /* DMR Homebrew password */
};

struct dvgw_lh {
    uint8_t valid;
    uint8_t active;
    uint8_t proto;
    uint32_t src_id;                    /* DMR / P25 / NXDN numeric ID */
    char call[16];                      /* callsign or numeric ID */
    char target[16];                    /* "TG 20899", "DCS033 C", "ALL"... */
    uint32_t start_ms;
    uint16_t dur_s;
};

struct dvgw_status {
    enum dvgw_state state;
    int active_idx;                     /* -1 if disconnected */
    uint8_t proto;
    char name[DVGW_NAME_LEN];
    char host[DVGW_HOST_LEN];
    uint16_t port;
    char module;
    uint32_t tg;
    uint32_t hs_id;                     /* DMR hotspot ID (e.g. 208123301) */
    char my_call[12];
    int talking;                        /* 1 while receiving voice stream */
    int tx_on;                          /* 1 while transmitting over Wi-Fi (0W RF) */
    uint32_t tx_start_ms;
    uint32_t src_id;                    /* active or last numeric src ID */
    uint32_t call_start_ms;
    int ts;                             /* DMR timeslot (1 or 2) */
    char talker[24];                    /* active or last caller */
    char target[24];                    /* active or last target/TG/module */
    char msg[48];                       /* human status / last error */
    uint32_t rx_pkts;
    uint32_t rx_frames;
    uint32_t tx_pkts;
    uint32_t seq;
};

/* Presets (thread-safe snapshots) */
int dvgw_count(void);
int dvgw_get(int idx, struct dvgw_entry *out);
int dvgw_group_of(int proto);
const char *dvgw_proto_name(int proto);
const char *dvgw_group_name(int grp);
const char *dvgw_state_name(enum dvgw_state s);

/* Control (callable from GUI, PTT hook, or console) */
void dvgw_enter_mode(void);             /* isolate & mute RF when opening MMDVM mode */
void dvgw_exit_mode(void);              /* disconnect MMDVM and restore RF mode cleanly */
int  dvgw_connect(int idx);
void dvgw_disconnect(void);
int  dvgw_set_tg(uint32_t tg);          /* unlink old TG (4000) & tune new DMR TG */
int  dvgw_set_module(char mod);         /* tune 'A'..'Z' module on active M17/DCS/REF */
void dvgw_tx_set(int on);               /* start/stop 0W RF network TX (mic -> UDP) */
int  dvgw_status_get(struct dvgw_status *out);
int  dvgw_lh_get(struct dvgw_lh *out, int max);

/* Wi-Fi task hooks (only called from wifi_task) */
int  dvgw_poll(int wifi_connected);
void dvgw_lost(void);

/* Remote task SD hooks (only called from remote_task) */
void dvgw_file_load(void);
void dvgw_file_poll(void);
void dvgw_request_reload(void);
void dvgw_request_save(void);

#endif
