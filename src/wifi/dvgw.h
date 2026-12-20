/* Wi-Fi Digital Voice Gateway Monitor (RX-only: M17, YSF, D-STAR DCS/XLX, DMR MMDVM).
 *
 * Streams live voice from amateur radio reflectors/talkgroups over Wi-Fi straight into
 * Open705's ARM vocoders (Codec 2, AMBE, AMBE+2) and SHARC speaker/Bluetooth output —
 * no RF antenna required. Presets live in \IC-705\DVGW.TXT on the microSD card. */
#ifndef DVGW_H
#define DVGW_H

#include <stdint.h>

#define DVGW_MAX       20
#define DVGW_LH_MAX    4
#define DVGW_NAME_LEN  20
#define DVGW_HOST_LEN  48
#define DVGW_PASS_LEN  32
#define DVGW_FILE      "DVGW.TXT"

enum dvgw_proto {
    DVGW_M17 = 0,
    DVGW_YSF = 1,
    DVGW_DCS = 2,                       /* D-STAR DCS / XLX reflectors */
    DVGW_DMR = 3,                       /* DMR Homebrew MMDVM (BM / FreeDMR / TGIF) */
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
    char module;                        /* 'A'..'Z' for M17 / DCS / XLX */
    uint32_t tg;                        /* Talkgroup for DMR (0 = all) */
    char pass[DVGW_PASS_LEN];           /* DMR Homebrew password */
};

struct dvgw_lh {
    uint8_t valid;
    uint8_t active;
    uint8_t proto;
    uint32_t src_id;                    /* DMR numeric ID (0 for callsign-only modes) */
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
    uint32_t src_id;                    /* active or last DMR src ID */
    uint32_t call_start_ms;
    int ts;                             /* DMR timeslot (1 or 2) */
    char talker[24];                    /* active or last caller */
    char target[24];                    /* active or last target/TG/module */
    char msg[48];                       /* human status / last error */
    uint32_t rx_pkts;
    uint32_t rx_frames;
    uint32_t seq;
};

/* Presets (thread-safe snapshots) */
int dvgw_count(void);
int dvgw_get(int idx, struct dvgw_entry *out);
const char *dvgw_proto_name(int proto);
const char *dvgw_state_name(enum dvgw_state s);

/* Control (callable from GUI or console) */
int dvgw_connect(int idx);
void dvgw_disconnect(void);
int dvgw_set_tg(uint32_t tg);           /* tune a DMR TG on the fly (no reconnect needed if on DMR) */
int dvgw_set_module(char mod);          /* tune 'A'..'Z' module on active M17/DCS reflector */
int dvgw_status_get(struct dvgw_status *out);
int dvgw_lh_get(struct dvgw_lh *out, int max);

/* Wi-Fi task hooks (only called from wifi_task) */
int dvgw_poll(int wifi_connected);
void dvgw_lost(void);

/* Remote task SD hooks (only called from remote_task) */
void dvgw_file_load(void);
void dvgw_file_poll(void);
void dvgw_request_reload(void);
void dvgw_request_save(void);

#endif
