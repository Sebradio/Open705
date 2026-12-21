/* MeshCore Companion Wi-Fi Client (TCP port 5000, binary protocol v3+) (meshcore.h).
 *
 * Connects to a MeshCore Companion Wi-Fi node (e.g. Heltec V3 ESP32-S3 LoRa 868 MHz)
 * over the IC-705 Wi-Fi link, syncs all channels (0..15) & contacts (with GPS for
 * MAP.BIN), runs official 0-hop nearby node discovery (CTL_TYPE_NODE_DISCOVER_REQ),
 * monitors Heltec battery voltage, journals the last 20 messages to \IC-705\MCLOG.TXT,
 * and sends messages / adverts / #hashtag or private channels. */
#ifndef WIFI_MESHCORE_H
#define WIFI_MESHCORE_H

#include <stdint.h>

#define MC_MAX_CONTACTS 64
#define MC_MAX_MSGS     32
#define MC_LOG_KEEP     20
#define MC_MAX_CHANNELS 16
#define MC_MAX_NEARBY   16
#define MC_HOST_MAX     48
#define MC_NAME_MAX     32
#define MC_TEXT_MAX     112

enum mc_state {
    MC_OFF = 0,
    MC_CONNECTING,
    MC_CONNECTED,
    MC_ERROR,
};

enum mc_node_type {
    MC_TYPE_CHAT     = 1,
    MC_TYPE_REPEATER = 2,
    MC_TYPE_ROOM     = 3,
    MC_TYPE_SENSOR   = 4,
};

struct mc_channel {
    uint8_t idx;
    uint8_t active;
    char    name[MC_NAME_MAX];
    uint8_t secret[16];
};

struct mc_contact {
    uint8_t  pubkey[6];                 /* 6-byte prefix (sufficient for DM matching) */
    uint8_t  type;                      /* MC_TYPE_* */
    uint8_t  path_len;                  /* hops, 0xFF = flood/unknown */
    char     name[MC_NAME_MAX];
    int      has_pos;
    int32_t  lat_e6, lon_e6;
    uint32_t last_ts;
};

struct mc_nearby {
    uint8_t  pubkey[6];
    uint8_t  type;                      /* MC_TYPE_* */
    int8_t   snr_in_x4;                 /* SNR received by us (quarter-dB) */
    int8_t   snr_out_x4;                /* SNR reported by remote node (quarter-dB) */
    int8_t   rssi;                      /* RSSI in dBm */
    char     name[MC_NAME_MAX];
    uint32_t tick_ms;
};

struct mc_msg {
    uint8_t  is_channel;                /* 1 = channel msg, 0 = direct contact msg */
    uint8_t  is_tx;                     /* 1 = sent by us */
    uint8_t  channel_idx;
    uint8_t  path_len;                  /* 0xFF direct */
    int8_t   snr_x4;                    /* SNR * 4 (dB = snr_x4 / 4.0) */
    char     sender[MC_NAME_MAX];
    char     text[MC_TEXT_MAX];
    uint32_t tick_ms;
};

struct mc_status {
    enum mc_state state;
    char     host[MC_HOST_MAX];
    uint16_t port;
    int      auto_connect;
    char     self_name[MC_NAME_MAX];
    int      self_has_pos;
    int32_t  self_lat_e6, self_lon_e6;
    uint32_t freq_hz;                   /* e.g. 869618000 */
    uint32_t bw_hz;                     /* e.g. 62500 */
    uint8_t  sf, cr, tx_dbm;
    uint16_t batt_mv;                   /* Heltec V3 battery voltage in mV */
    uint32_t storage_used_kb;
    uint32_t storage_total_kb;
    uint8_t  active_ch;                 /* selected channel 0..15 for TX */
    uint32_t rx_msgs, tx_msgs, rx_frames;
    char     info[64];
};

/* Called from wifi_task and remote_task */
int  meshcore_poll(int wifi_connected);
void meshcore_card_poll(void);

/* Thread-safe control & accessors (GUI / console) */
void     meshcore_get_status(struct mc_status *out);
void     meshcore_set_target(const char *host, uint16_t port);
void     meshcore_connect(int on);
void     meshcore_sync(void);
void     meshcore_discover(void);       /* Official 0-hop CTL_TYPE_NODE_DISCOVER_REQ + contacts/ch sync */
int      meshcore_discover_remaining_s(void);
int      meshcore_send_channel(uint8_t ch_idx, const char *text);
void     meshcore_send_advert(void);
void     meshcore_clear(void);

/* Multi-channel management (0..15) */
int      meshcore_channel_get(int idx, struct mc_channel *out);
int      meshcore_channel_count(void);
int      meshcore_channel_msg_count(uint8_t idx);
void     meshcore_channel_name(uint8_t idx, char *out, int sz);
int      meshcore_active_channel(void);
void     meshcore_set_active_channel(int idx);
int      meshcore_next_channel(void);
int      meshcore_add_hashtag_channel(const char *name);
int      meshcore_add_private_channel(const char *name, char *hex_out, int hex_sz);
int      meshcore_set_channel(int idx, const char *name, const uint8_t secret[16]);
int      meshcore_del_channel(int idx);

/* Nearby discovery results & full contacts directory */
int      meshcore_nearby_count(void);
int      meshcore_nearby_get(int idx, struct mc_nearby *out);
int      meshcore_contact_count(void);
int      meshcore_contact_get(int idx, struct mc_contact *out);

/* Message journal (up to 32 in RAM, 20 persisted to \IC-705\MCLOG.TXT) */
int      meshcore_msg_count(void);
int      meshcore_msg_get(int newest_idx, struct mc_msg *out);
uint32_t meshcore_seq(void);

/* Protocol parser self-test (synthetic binary frames -> returns 0 on PASS) */
int      meshcore_self_test(void);

#endif
