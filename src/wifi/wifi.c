/* Wi-Fi as a station (wifi.h): the Wi-Fi task, which alone drives the
 * module through the SimpleLink host driver (nwp.c), and WIFI.TXT.
 *
 * Starting: the module powered as stock does it, sl_Start, then the
 * NWP's settings made non-persistent (SL_DEVICE_GENERAL_PERSISTENT 0) so
 * that nothing done here reaches its flash. No connection policy or
 * profile is set: joining is sl_WlanConnect with what WIFI.TXT holds,
 * again 10 s after the network is lost. DHCP is the NWP's own (its
 * default). The NWP's role (station or access point) is stock's, kept
 * in its flash; a module left as an access point is reported, not
 * changed.
 *
 * The SimpleLink events come in this task too, from inside the driver
 * (nwp_sync_wait, nwp_poll): they only note what happened. */
#define LOG_TAG "wifi"
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "nwp.h"
#include "wifi.h"
#include <ti/drivers/net/wifi/simplelink.h>

#define RETRY_MS        10000           /* joining again after a loss or a failure */
#define RSSI_MS         2000
#define FILE_DATE       0x5B87          /* as SETTINGS.BIN's: no clock for files yet */

static struct wifi_status st = { .scan_n = -1 };

/* what WIFI.TXT says, and the requests */
static struct {
    int loaded;                         /* the card was read (or there is none) */
    int on;
    char ssid[WIFI_SSID_MAX + 1];
    char pass[WIFI_PASS_MAX + 1];
} cfg;
static volatile int file_dirty;         /* cfg changed on the radio: to the card */
static volatile int connect_asked, scan_asked, off_asked;

/* the task's own */
static int running;                     /* sl_Start done */
static int restart_needed;              /* a fatal event: stop and start again */
static uint32_t lost_at;                /* when to join again: 0 not waiting */
static uint32_t rssi_at;
static int rx_stat_on;

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static void changed(void)
{
    st.changes++;
}

static void say_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say_msg(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    taskENTER_CRITICAL();
    vformat(st.msg, sizeof st.msg, fmt, ap);
    changed();
    taskEXIT_CRITICAL();
    va_end(ap);
    LOGI("%s", st.msg);
}

static void set_state(enum wifi_state s)
{
    taskENTER_CRITICAL();
    st.state = s;
    if (s != WIFI_CONNECTED)
        st.ip = st.gateway = st.dns = 0;
    if (s != WIFI_CONNECTED && s != WIFI_NO_IP)
        st.rssi = 0;
    changed();
    taskEXIT_CRITICAL();
}

static void copy_ssid(char *to, const uint8_t *from, int n)
{
    if (n > WIFI_SSID_MAX)
        n = WIFI_SSID_MAX;
    memcpy(to, from, n);
    to[n] = 0;
}

/* ------------------------------------------------------------ the events */

void wifi_wlan_event(SlWlanEvent_t *e)
{
    if (!e)
        return;
    switch (e->Id) {
    case SL_WLAN_EVENT_CONNECT:
        taskENTER_CRITICAL();
        copy_ssid(st.ssid, e->Data.Connect.SsidName, e->Data.Connect.SsidLen);
        taskEXIT_CRITICAL();
        set_state(WIFI_NO_IP);
        lost_at = 0;
        say_msg("joined %s", st.ssid);
        break;
    case SL_WLAN_EVENT_DISCONNECT:
        if (st.state == WIFI_OFF)
            break;
        set_state(cfg.ssid[0] ? WIFI_CONNECTING : WIFI_NO_SSID);
        if (e->Data.Disconnect.ReasonCode != SL_WLAN_DISCONNECT_USER_INITIATED) {
            say_msg("not joined (reason %d), again in 10 s", e->Data.Disconnect.ReasonCode);
            lost_at = now_ms();
        }
        rx_stat_on = 0;
        break;
    default:
        LOGD("WLAN event %lu", (unsigned long)e->Id);
        break;
    }
}

void wifi_netapp_event(SlNetAppEvent_t *e)
{
    if (!e)
        return;
    switch (e->Id) {
    case SL_NETAPP_EVENT_IPV4_ACQUIRED:
        set_state(WIFI_CONNECTED);
        taskENTER_CRITICAL();
        st.ip = e->Data.IpAcquiredV4.Ip;
        st.gateway = e->Data.IpAcquiredV4.Gateway;
        st.dns = e->Data.IpAcquiredV4.Dns;
        changed();
        taskEXIT_CRITICAL();
        say_msg("address %lu.%lu.%lu.%lu", st.ip >> 24 & 255, st.ip >> 16 & 255,
                st.ip >> 8 & 255, st.ip & 255);
        break;
    case SL_NETAPP_EVENT_IPV4_LOST:
    case SL_NETAPP_EVENT_DHCP_IPV4_ACQUIRE_TIMEOUT:
        if (st.state == WIFI_CONNECTED)
            set_state(WIFI_NO_IP);
        say_msg("no address from DHCP");
        break;
    default:
        LOGD("NetApp event %lu", (unsigned long)e->Id);
        break;
    }
}

void wifi_device_event(SlDeviceEvent_t *e)
{
    if (e)
        LOGI("device event %lu", (unsigned long)e->Id);
}

void wifi_sock_event(SlSockEvent_t *e)
{
    (void)e;
}

void wifi_fatal_event(SlDeviceFatal_t *e)
{
    say_msg("module error %lu: restarting it", e ? (unsigned long)e->Id : 0ul);
    restart_needed = 1;
}

/* ------------------------------------------------------------ the task */

static void stop(void)
{
    if (running) {
        sl_Stop(200);
        running = 0;
    }
    nwp_power(0);
    rx_stat_on = 0;
    lost_at = 0;
    set_state(WIFI_OFF);
}

static void join(void)
{
    SlWlanSecParams_t sp;
    char ssid[WIFI_SSID_MAX + 1], pass[WIFI_PASS_MAX + 1];
    int r;

    taskENTER_CRITICAL();
    memcpy(ssid, cfg.ssid, sizeof ssid);
    memcpy(pass, cfg.pass, sizeof pass);
    taskEXIT_CRITICAL();
    lost_at = 0;
    if (st.state == WIFI_NO_IP || st.state == WIFI_CONNECTED)
        sl_WlanDisconnect();            /* another network was asked for */
    taskENTER_CRITICAL();
    memcpy(st.ssid, ssid, sizeof ssid);
    st.have_pass = pass[0] != 0;
    taskEXIT_CRITICAL();
    if (!ssid[0]) {
        set_state(WIFI_NO_SSID);
        return;
    }
    sp.Type = pass[0] ? SL_WLAN_SEC_TYPE_WPA_WPA2 : SL_WLAN_SEC_TYPE_OPEN;
    sp.Key = (_i8 *)pass;
    sp.KeyLen = (_u8)strlen(pass);
    set_state(WIFI_CONNECTING);
    r = sl_WlanConnect((const _i8 *)ssid, (_i16)strlen(ssid), 0, pass[0] ? &sp : 0, 0);
    if (r < 0) {
        say_msg("could not ask to join %s (%d), again in 10 s", ssid, r);
        lost_at = now_ms();
    } else {
        say_msg("joining %s", ssid);
    }
}

static void start(void)
{
    SlDeviceVersion_t v;
    _u8 opt8, persistent = 0;
    _u16 opt, len;
    int role;

    set_state(WIFI_STARTING);
    nwp_power(1);
    role = sl_Start(0, 0, 0);
    if (role < 0) {
        nwp_power(0);
        set_state(WIFI_FAILED);
        say_msg("the module did not start (%d)", role);
        return;
    }
    running = 1;
    restart_needed = 0;
    /* first of all: nothing from here on into the module's flash */
    if (sl_DeviceSet(SL_DEVICE_GENERAL, SL_DEVICE_GENERAL_PERSISTENT, 1, &persistent) < 0)
        LOGW("could not make the settings non-persistent");
    opt8 = SL_DEVICE_GENERAL_VERSION;
    len = sizeof v;
    memset(&v, 0, sizeof v);
    if (sl_DeviceGet(SL_DEVICE_GENERAL, &opt8, &len, (_u8 *)&v) >= 0) {
        taskENTER_CRITICAL();
        format(st.version, sizeof st.version, "NWP %d.%d.%d.%d, chip %lx",
               v.NwpVersion[0], v.NwpVersion[1], v.NwpVersion[2], v.NwpVersion[3],
               (unsigned long)v.ChipId);
        taskEXIT_CRITICAL();
    }
    opt = 0;
    len = 6;
    if (sl_NetCfgGet(SL_NETCFG_MAC_ADDRESS_GET, &opt, &len, st.mac) >= 0)
        st.have_mac = 1;
    LOGI("started as role %d; %s", role, st.version);
    if (role != ROLE_STA) {
        set_state(WIFI_FAILED);
        say_msg("the module is an access point (stock's WLAN Set): not changed");
        return;
    }
    join();
}

static void read_rssi(void)
{
    SlWlanGetRxStatResponse_t s;

    if (!rx_stat_on) {
        if (sl_WlanRxStatStart() < 0)
            return;
        rx_stat_on = 1;
        return;                         /* nothing collected yet */
    }
    memset(&s, 0, sizeof s);
    if (sl_WlanRxStatGet(&s, 0) >= 0 && s.AvarageMgMntRssi) {
        taskENTER_CRITICAL();
        st.rssi = s.AvarageMgMntRssi;
        changed();
        taskEXIT_CRITICAL();
    }
}

static void scan(void)
{
    static SlWlanNetworkEntry_t e[WIFI_SCAN_MAX];
    struct wifi_net *out = st.scan;
    int n = -1;

    taskENTER_CRITICAL();
    st.scanning = 1;
    changed();
    taskEXIT_CRITICAL();
    for (int tries = 0; tries < 8; tries++) {
        n = sl_WlanGetNetworkList(0, WIFI_SCAN_MAX, e);
        if (n != SL_ERROR_WLAN_GET_NETWORK_LIST_EAGAIN)
            break;
        for (uint32_t t0 = now_ms(); now_ms() - t0 < 1000;) {      /* the NWP scans */
            nwp_poll();
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    taskENTER_CRITICAL();
    st.scanning = 0;
    st.scan_n = 0;
    /* each name once, the strongest; the strongest first */
    for (int i = 0; i < n; i++) {
        struct wifi_net w;
        int j;

        if (!e[i].SsidLen || !e[i].Ssid[0])
            continue;                   /* a hidden network */
        copy_ssid(w.ssid, e[i].Ssid, e[i].SsidLen);
        w.rssi = e[i].Rssi;
        w.secure = SL_WLAN_SCAN_RESULT_SEC_TYPE_BITMAP(e[i].SecurityInfo) != 0;
        w.channel = e[i].Channel;
        for (j = 0; j < st.scan_n && strcmp(out[j].ssid, w.ssid); j++)
            ;
        if (j < st.scan_n) {
            if (w.rssi <= out[j].rssi)
                continue;
            memmove(out + j, out + j + 1, (st.scan_n - j - 1) * sizeof *out);
            st.scan_n--;
        }
        for (j = st.scan_n; j > 0 && out[j - 1].rssi < w.rssi; j--)
            out[j] = out[j - 1];
        out[j] = w;
        st.scan_n++;
    }
    changed();
    taskEXIT_CRITICAL();
    if (n < 0)
        say_msg("scan failed (%d)", n);
    else
        LOGI("scan: %d networks", st.scan_n);
}

static void wifi_task(void *arg)
{
    /* WIFI.TXT first (the remote task reads it once the card is open);
     * off if there is no card after 15 s */
    for (uint32_t t0 = now_ms(); !cfg.loaded && now_ms() - t0 < 15000;)
        vTaskDelay(pdMS_TO_TICKS(50));
    cfg.loaded = 1;
    for (;;) {
        int want = cfg.on && !off_asked;

        if (want && !running && st.state != WIFI_FAILED)
            start();
        if ((!want || restart_needed) && (running || st.state != WIFI_OFF)) {
            stop();
            restart_needed = 0;
        }
        if (!running) {
            connect_asked = scan_asked = 0;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (connect_asked) {
            connect_asked = 0;
            join();
        }
        if (scan_asked) {
            scan_asked = 0;
            scan();
        }
        if (lost_at && now_ms() - lost_at > RETRY_MS)
            join();
        if ((st.state == WIFI_CONNECTED || st.state == WIFI_NO_IP) &&
            now_ms() - rssi_at > RSSI_MS) {
            rssi_at = now_ms();
            read_rssi();
        }
        nwp_poll();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void wifi_init(void)
{
    static int started;

    if (!started) {
        started = 1;
        xTaskCreate(wifi_task, "wifi", 2048, 0, 1, 0);
    }
}

void wifi_status(struct wifi_status *s)
{
    taskENTER_CRITICAL();
    *s = st;
    s->on = cfg.on;
    taskEXIT_CRITICAL();
}

/* ------------------------------------------------------------ requests */

void wifi_set_on(int on)
{
    taskENTER_CRITICAL();
    on = !!on;
    if (cfg.on != on) {
        cfg.on = on;
        file_dirty = 1;
    }
    if (on && st.state == WIFI_FAILED)
        st.state = WIFI_OFF;            /* a new try */
    changed();
    taskEXIT_CRITICAL();
}

void wifi_set_network(const char *ssid, const char *pass)
{
    taskENTER_CRITICAL();
    format(cfg.ssid, sizeof cfg.ssid, "%s", ssid ? ssid : "");
    format(cfg.pass, sizeof cfg.pass, "%s", pass ? pass : "");
    file_dirty = 1;
    connect_asked = 1;
    changed();
    taskEXIT_CRITICAL();
}

void wifi_scan(void)
{
    scan_asked = 1;
}

void wifi_off_wait(uint32_t ms)
{
    off_asked = 1;
    for (uint32_t t0 = now_ms(); (running || st.state != WIFI_OFF) && now_ms() - t0 < ms;)
        vTaskDelay(pdMS_TO_TICKS(20));
}

/* ------------------------------------------------------------ WIFI.TXT */

static uint8_t text[512] __attribute__((aligned(4)));

/* @line's value after "KEY=", or 0 */
static const char *value_of(const char *line, const char *key)
{
    unsigned n = strlen(key);

    if (strncmp(line, key, n) || line[n] != '=')
        return 0;
    return line + n + 1;
}

void wifi_file_load(void)
{
    uint32_t cluster, size;
    int on = 0;
    char ssid[WIFI_SSID_MAX + 1] = "", pass[WIFI_PASS_MAX + 1] = "";

    if (ic705_dir && !fat_find_in(ic705_dir, WIFI_FILE, 0, &cluster, &size) &&
        size < sizeof text && !fat_load(cluster, size, text, sizeof text)) {
        char *p = (char *)text;

        text[size] = 0;
        while (*p) {
            char *line = p, *end;
            const char *v;

            while (*p && *p != '\n')
                p++;
            end = p;
            if (*p)
                p++;
            if (end > line && end[-1] == '\r')
                end--;
            *end = 0;
            if ((v = value_of(line, "WLAN")))
                on = !strcmp(v, "ON");
            else if ((v = value_of(line, "SSID")))
                format(ssid, sizeof ssid, "%s", v);
            else if ((v = value_of(line, "PASSWORD")))
                format(pass, sizeof pass, "%s", v);
        }
        LOGI("%s: WLAN %s, SSID \"%s\"%s", WIFI_FILE, on ? "ON" : "OFF", ssid,
             pass[0] ? ", with a password" : "");
    } else {
        LOGI("no %s: Wi-Fi off", WIFI_FILE);
    }
    taskENTER_CRITICAL();
    cfg.on = on;
    memcpy(cfg.ssid, ssid, sizeof ssid);
    memcpy(cfg.pass, pass, sizeof pass);
    st.have_pass = pass[0] != 0;
    memcpy(st.ssid, ssid, sizeof ssid);
    cfg.loaded = 1;
    changed();
    taskEXIT_CRITICAL();
}

void wifi_file_poll(void)
{
    int n, r;

    if (!file_dirty || !ic705_dir)
        return;
    taskENTER_CRITICAL();
    file_dirty = 0;
    n = format((char *)text, sizeof text,
               "# Open705 Wi-Fi. WLAN ON or OFF; PASSWORD empty for an open network.\r\n"
               "# The radio rewrites this file when they are changed on it.\r\n"
               "WLAN=%s\r\nSSID=%s\r\nPASSWORD=%s\r\n",
               cfg.on ? "ON" : "OFF", cfg.ssid, cfg.pass);
    taskEXIT_CRITICAL();
    if ((r = fat_write(ic705_dir, WIFI_FILE, text, n, FILE_DATE, 0)))
        LOGW("%s not saved: %s", WIFI_FILE, error_name(r));
}

/* ------------------------------------------------------------ console */

static const char *const state_names[] = {
    "off", "starting", "on, no network chosen", "joining", "joined, no address yet",
    "connected", "failed",
};

void wifi_say_status(void)
{
    struct wifi_status s;

    wifi_status(&s);
    say("Wi-Fi %s: %s; SSID \"%s\"%s; IRQ line %d\n", s.on ? "ON" : "OFF",
        state_names[s.state], s.ssid, s.have_pass ? ", password set" : "", nwp_irq_line());
    if (s.version[0])
        say("%s\n", s.version);
    if (s.have_mac)
        say("MAC %02x:%02x:%02x:%02x:%02x:%02x\n", s.mac[0], s.mac[1], s.mac[2], s.mac[3],
            s.mac[4], s.mac[5]);
    if (s.ip)
        say("IP %lu.%lu.%lu.%lu, gateway %lu.%lu.%lu.%lu, RSSI %d dBm\n",
            s.ip >> 24 & 255, s.ip >> 16 & 255, s.ip >> 8 & 255, s.ip & 255,
            s.gateway >> 24 & 255, s.gateway >> 16 & 255, s.gateway >> 8 & 255,
            s.gateway & 255, s.rssi);
    if (s.msg[0])
        say("last: %s\n", s.msg);
    if (s.scanning)
        say("scanning\n");
    for (int i = 0; i < s.scan_n; i++)
        say("  %s, %d dBm, channel %d, %s\n", s.scan[i].ssid, s.scan[i].rssi, s.scan[i].channel,
            s.scan[i].secure ? "locked" : "open");
}
