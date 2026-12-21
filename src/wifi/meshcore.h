/* MeshCore Companion Wi-Fi Client (TCP port 5000, binary protocol v3) (meshcore.c).
 *
 * Connects to a MeshCore Companion Wi-Fi node (e.g. Heltec V3 ESP32-S3 LoRa 868 MHz)
 * over the IC-705 Wi-Fi link, syncs contacts (with GPS coordinates for MAP.BIN),
 * receives direct & channel messages in real time, and sends channel messages /
 * self-adverts from the IC-705 touchscreen or console. */
#ifndef WIFI_MESHCORE_H
#define WIFI_MESHCORE_H

#include <stdint.h>

#define MC_MAX_CONTACTS 32
#define MC_MAX_MSGS     32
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

struct mc_contact {
    uint8_t  pubkey[6];                 /* 6-byte prefix (sufficient for DM matching) */
    uint8_t  type;                      /* MC_TYPE_* */
    uint8_t  path_len;                  /* hops, 0xFF = flood/unknown */
    char     name[MC_NAME_MAX];
    int      has_pos;
    int32_t  lat_e6, lon_e6;
    uint32_t last_ts;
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
    uint32_t freq_hz;                   /* e.g. 869525000 */
    uint32_t bw_hz;                     /* e.g. 250000 */
    uint8_t  sf, cr, tx_dbm;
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
int      meshcore_send_channel(uint8_t ch_idx, const char *text);
void     meshcore_send_advert(void);
void     meshcore_clear(void);

int      meshcore_contact_count(void);
int      meshcore_contact_get(int idx, struct mc_contact *out);
int      meshcore_msg_count(void);
int      meshcore_msg_get(int newest_idx, struct mc_msg *out);
uint32_t meshcore_seq(void);

/* Protocol parser self-test (synthetic binary frames -> returns 0 on PASS) */
int      meshcore_self_test(void);

#endif
