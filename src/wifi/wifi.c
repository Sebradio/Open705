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
 * (nwp_sync_wait, nwp_poll): they only note what happened. The network
 * command line's sockets (netcon.c) are driven from this task as well. */
#define LOG_TAG "wifi"
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "netcon.h"
#include "web.h"
#include "tci.h"
#include "tci_server.h"
#include "dvgw.h"
#include "meshcore.h"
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
    int console;
    char console_pass[WIFI_PASS_MAX + 1];
    char name[WIFI_NAME_MAX + 1];
    int power_save;
    int tci;                            /* off unless asked for: TCI has no password */
} cfg = { .console = 1, .name = WIFI_NAME };
static volatile int file_dirty;         /* cfg changed on the radio: to the card */
static volatile int connect_asked, scan_asked;
static volatile int off_asked;          /* 1: off for good (switching off); 2: the same,
                                         * the module left powered (restart) */

/* the task's own */
static int running;                     /* sl_Start done */
static int ps_set = -1;                 /* the power policy the module has; -1 TI's own */
static int restart_needed;              /* a fatal event: stop and start again */
static uint32_t lost_at;                /* when to join again: 0 not waiting */
static uint32_t rssi_at, check_at;
static int rx_stat_on;
static int con_listening;               /* the network console as last shown */
static uint32_t con_client;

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

/* @keep_power: the module stopped but left powered, for a program that
 * starts right after (restart): powered again within a second or two of
 * going off, it failed its calibration [radio, 2026-12-13]; the next
 * program's nwp_power(1) resets it */
static void stop(int keep_power)
{
    if (running) {
        netcon_stop();                  /* the client hears the last words */
        sl_Stop(200);
        running = 0;
    }
    netcon_lost();
    dvgw_lost();
    if (!keep_power)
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

/* 802.11 power save (POWER_SAVE), off unless asked for. Asleep between
 * the AP's beacons, the module misses mDNS queries (NAME.local is not
 * found) and takes what is sent to it two to three times as slowly; awake
 * it draws more current. Not persistent, as everything here. */
static void set_power_save(int on)
{
    int r = sl_WlanPolicySet(SL_WLAN_POLICY_PM,
                             on ? SL_WLAN_NORMAL_POLICY : SL_WLAN_ALWAYS_ON_POLICY, NULL, 0);

    if (r < 0)
        LOGW("power save %s: %d", on ? "on" : "off", r);
    ps_set = on;                        /* not again and again if it failed */
}

/* NAME.local: the NWP's own mDNS answers for its device name (the URN,
 * TI's default "mysimplelink"); not persistent, as everything here */
static void name_on_network(void)
{
    char name[WIFI_NAME_MAX + 1];
    int r;

    taskENTER_CRITICAL();
    memcpy(name, cfg.name, sizeof name);
    taskEXIT_CRITICAL();
    r = sl_NetAppSet(SL_NETAPP_DEVICE_ID, SL_NETAPP_DEVICE_URN, (_u8)strlen(name), (_u8 *)name);
    if (r < 0)
        LOGW("device name %s: %d", name, r);
    r = sl_NetAppStart(SL_NETAPP_MDNS_ID);
    if (r < 0 && r != SL_ERROR_NET_APP_MDNS_ALREADY_STARTED)
        LOGW("mDNS: %d", r);
}

static void start(void)
{
    SlDeviceVersion_t v;
    _u8 opt8, persistent = 0;
    _u16 opt, len;
    int role;

    set_state(WIFI_STARTING);
    for (int tries = 0;; tries++) {
        nwp_power(1);
        role = sl_Start(0, 0, 0);
        if (role >= 0)
            break;
        sl_Stop(0);                     /* the driver's state too: else "already started" */
        nwp_power(0);
        if (tries == 2) {
            set_state(WIFI_FAILED);
            say_msg("the module did not start (%d)", role);
            return;
        }
        /* off too short a time before (see stop): off a while, again. A
         * calibration that failed can be followed by another failure
         * (-4110 seen after quick restarts of APP.BIN): three tries, off
         * 3 s then 6 s */
        LOGW("the module did not start (%d): off %d s, then again", role, 3 * (tries + 1));
        vTaskDelay(pdMS_TO_TICKS(3000 * (tries + 1)));
    }
    running = 1;
    restart_needed = 0;
    /* first of all: nothing from here on into the module's flash */
    if (sl_DeviceSet(SL_DEVICE_GENERAL, SL_DEVICE_GENERAL_PERSISTENT, 1, &persistent) < 0)
        LOGW("could not make the settings non-persistent");
    ps_set = -1;                        /* the task sets POWER_SAVE */
    /* every event to us: a mask left in the NWP's flash would hide the
     * joining's (cleared until the next start only: not persistent) */
    for (_u8 c = SL_DEVICE_EVENT_CLASS_DEVICE; c <= SL_DEVICE_EVENT_CLASS_NETUTIL; c++) {
        _u32 mask = 0;

        if (sl_DeviceEventMaskGet(c, &mask) >= 0 && mask) {
            LOGI("event class %d was masked: %08lx", c, (unsigned long)mask);
            sl_DeviceEventMaskSet(c, 0);
        }
    }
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
    name_on_network();
    join();
}

/* joining, and no word for a while: does the NWP have an address all the
 * same? (if an event was lost) */
static void check_address(void)
{
    SlNetCfgIpV4Args_t a;
    SlWlanConnStatusParam_t c;
    _u16 len = sizeof c, dhcp = 0;

    memset(&c, 0, sizeof c);
    if (sl_WlanGet(SL_WLAN_CONNECTION_INFO, 0, &len, (_u8 *)&c) >= 0)
        LOGD("the NWP says: connection %u, security %u", c.ConnStatus, c.SecType);
    len = sizeof a;
    memset(&a, 0, sizeof a);
    if (sl_NetCfgGet(SL_NETCFG_IPV4_STA_ADDR_MODE, &dhcp, &len, (_u8 *)&a) < 0 || !a.Ip)
        return;
    LOGW("an address with no event: %lu.%lu.%lu.%lu", a.Ip >> 24 & 255, a.Ip >> 16 & 255,
         a.Ip >> 8 & 255, a.Ip & 255);
    set_state(WIFI_CONNECTED);
    taskENTER_CRITICAL();
    st.ip = a.Ip;
    st.gateway = a.IpGateway;
    st.dns = a.IpDnsServer;
    changed();
    taskEXIT_CRITICAL();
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
    /* the first ask starts a scan and says EAGAIN: asked again every
     * 250 ms, the list comes as soon as the NWP has it (some seconds) */
    for (int tries = 0; tries < 32; tries++) {
        n = sl_WlanGetNetworkList(0, WIFI_SCAN_MAX, e);
        if (n != SL_ERROR_WLAN_GET_NETWORK_LIST_EAGAIN)
            break;
        for (uint32_t t0 = now_ms(); now_ms() - t0 < 250;) {       /* the NWP scans */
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
        {
            char name[WIFI_SSID_MAX + 1];
            unsigned sec = (uint16_t)e[i].SecurityInfo;

            copy_ssid(name, e[i].Ssid, e[i].SsidLen);
            /* wlan.h's SL_WLAN_SCAN_RESULT_*: type 0 open, 1 WEP, 2 WPA,
             * 4 WPA2, 5 WPA3, 6 WPA/WPA2; keys 0 PSK256, 1 802.1X, 2 PSK,
             * 3 SAE; ciphers 4 TKIP, 8 CCMP */
            LOGD("scan: %s ch %d %d dBm: type %u, keys %u, group %u, pairwise %u, PMF %u/%u",
                 name, e[i].Channel, e[i].Rssi, sec >> 8 & 7, sec >> 11 & 3, sec & 15,
                 sec >> 4 & 15, sec >> 14 & 1, sec >> 15 & 1);
        }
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
        int want = cfg.on && !off_asked, busy, tci;

        if (want && !running && st.state != WIFI_FAILED)
            start();
        if ((!want || restart_needed) && (running || st.state != WIFI_OFF)) {
            stop(off_asked == 2);
            restart_needed = 0;
        }
        if (!running) {
            connect_asked = scan_asked = 0;
            st.scanning = 0;                /* none will come */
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
        if ((st.state == WIFI_CONNECTING || st.state == WIFI_NO_IP) &&
            now_ms() - check_at > 5000) {
            check_at = now_ms();
            check_address();
        }
        taskENTER_CRITICAL();
        netcon_config(cfg.console, cfg.console_pass);
        tci = cfg.tci;
        taskEXIT_CRITICAL();
        tci_server_config(tci);         /* outside: switching off closes sockets */
        if (running && cfg.power_save != ps_set)
            set_power_save(cfg.power_save);
        /* serving the network console: its sl_Select is the wait */
        busy = netcon_poll(st.state == WIFI_CONNECTED);
        if (dvgw_poll(st.state == WIFI_CONNECTED))
            busy = 1;
        if (meshcore_poll(st.state == WIFI_CONNECTED))
            busy = 1;
        if (netcon_listening() != con_listening || netcon_client() != con_client) {
            con_listening = netcon_listening();     /* for the WLAN page */
            con_client = netcon_client();
            taskENTER_CRITICAL();
            changed();
            taskEXIT_CRITICAL();
        }
        nwp_poll();
        if (!busy)
            nwp_wait(10);               /* the NWP or another task wakes it */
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
    s->console_on = cfg.console;
    s->console_has_pass = cfg.console_pass[0] != 0;
    memcpy(s->name, cfg.name, sizeof s->name);
    s->power_save = cfg.power_save;
    s->console_listening = netcon_listening();
    s->console_client = netcon_client();
    s->tci_on = cfg.tci;
    s->tci_listening = tci_server_listening();
    s->tci_clients = tci_server_clients();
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
    taskENTER_CRITICAL();
    scan_asked = 1;
    st.scanning = 1;                    /* from now: a wifi_scan_wait sees it at once */
    taskEXIT_CRITICAL();
}

int wifi_scanning(void)
{
    return st.scanning;
}

int wifi_scan_possible(void)
{
    return cfg.on && !off_asked && st.state != WIFI_FAILED && st.state != WIFI_OFF;
}

void wifi_set_console(int on, const char *pass)
{
    taskENTER_CRITICAL();
    cfg.console = !!on;
    if (pass)
        format(cfg.console_pass, sizeof cfg.console_pass, "%s", pass);
    file_dirty = 1;
    changed();
    taskEXIT_CRITICAL();
}

void wifi_set_tci(int on)
{
    taskENTER_CRITICAL();
    cfg.tci = !!on;
    file_dirty = 1;
    changed();
    taskEXIT_CRITICAL();
}

void wifi_set_power_save(int on)
{
    taskENTER_CRITICAL();
    cfg.power_save = !!on;
    file_dirty = 1;
    changed();
    taskEXIT_CRITICAL();
}

static void off_wait(int how, uint32_t ms)
{
    off_asked = how;
    for (uint32_t t0 = now_ms(); (running || st.state != WIFI_OFF) && now_ms() - t0 < ms;)
        vTaskDelay(pdMS_TO_TICKS(20));
}

void wifi_off_wait(uint32_t ms)
{
    off_wait(1, ms);
}

void wifi_leave_wait(uint32_t ms)
{
    off_wait(2, ms);
}

/* ------------------------------------------------------------ WIFI.TXT */

/* WIFI.TXT read and written: the file with every value at its longest
 * (SSID 32, the passwords 63, NAME 32, TCI) is about 740 bytes (issue #35) */
static uint8_t text[1024] __attribute__((aligned(4)));

/* @line's value after "KEY=", or 0 */
static const char *value_of(const char *line, const char *key)
{
    unsigned n = strlen(key);

    if (strncmp(line, key, n) || line[n] != '=')
        return 0;
    return line + n + 1;
}

/* a host name mDNS can carry: letters, digits and '-' */
static int good_name(const char *s)
{
    int n = 0;

    for (; *s; s++, n++)
        if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') ||
              (*s >= '0' && *s <= '9') || *s == '-'))
            return 0;
    return n >= 1 && n <= WIFI_NAME_MAX;
}

void wifi_file_load(void)
{
    uint32_t cluster, size;
    int on = 0, console = 1;
    char ssid[WIFI_SSID_MAX + 1] = "", pass[WIFI_PASS_MAX + 1] = "";
    char cpass[WIFI_PASS_MAX + 1] = "", name[WIFI_NAME_MAX + 1] = WIFI_NAME;
    int power_save = 0, tci = 0;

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
            else if ((v = value_of(line, "CONSOLE")))
                console = strcmp(v, "OFF") != 0;
            else if ((v = value_of(line, "CONSOLE_PASSWORD")))
                format(cpass, sizeof cpass, "%s", v);
            else if ((v = value_of(line, "POWER_SAVE")))
                power_save = !strcmp(v, "ON");
            else if ((v = value_of(line, "TCI")))
                tci = !strcmp(v, "ON");
            else if ((v = value_of(line, "NAME")) && good_name(v))
                format(name, sizeof name, "%s", v);
        }
        LOGI("%s: WLAN %s, SSID \"%s\"%s; console %s%s; TCI %s", WIFI_FILE, on ? "ON" : "OFF",
             ssid, pass[0] ? ", with a password" : "", console ? "ON" : "OFF",
             cpass[0] ? ", with a password" : "", tci ? "ON" : "OFF");
    } else {
        LOGI("no %s: Wi-Fi off", WIFI_FILE);
    }
    taskENTER_CRITICAL();
    cfg.on = on;
    memcpy(cfg.ssid, ssid, sizeof ssid);
    memcpy(cfg.pass, pass, sizeof pass);
    cfg.console = console;
    memcpy(cfg.console_pass, cpass, sizeof cpass);
    memcpy(cfg.name, name, sizeof name);
    cfg.power_save = power_save;
    cfg.tci = tci;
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
               "# CONSOLE ON or OFF: the command line on TCP port %d;\r\n"
               "# CONSOLE_PASSWORD empty: none asked for.\r\n"
               "# NAME: the radio on the network is NAME.local (letters, digits, '-').\r\n"
               "# POWER_SAVE ON: less current, but slower and NAME.local not found.\r\n"
               "# TCI ON: receive-only TCI on TCP port %d, with the console; no password.\r\n"
               "# The radio rewrites this file when they are changed on it.\r\n"
               "WLAN=%s\r\nSSID=%s\r\nPASSWORD=%s\r\nCONSOLE=%s\r\nCONSOLE_PASSWORD=%s\r\n"
               "NAME=%s\r\nPOWER_SAVE=%s\r\nTCI=%s\r\n",
               NETCON_PORT, TCI_PORT, cfg.on ? "ON" : "OFF", cfg.ssid, cfg.pass,
               cfg.console ? "ON" : "OFF", cfg.console_pass, cfg.name,
               cfg.power_save ? "ON" : "OFF", cfg.tci ? "ON" : "OFF");
    taskEXIT_CRITICAL();
    if (n >= (int)sizeof text) {        /* format() says how long it would be: never past the buffer */
        LOGW("%s not saved: too long", WIFI_FILE);
        return;
    }
    if ((r = fat_write(ic705_dir, WIFI_FILE, text, n, FILE_DATE, 0)))
        LOGW("%s not saved: %s", WIFI_FILE, error_name(r));
}

/* ------------------------------------------------------------ console */

/* what each state means for the user: connected or not, and why */
static const char *const state_names[] = {
    "off",
    "starting the module; not connected",
    "not connected: no network chosen (wifi scan; wifi join SSID PASSWORD)",
    "joining the network; not connected yet",
    "joined, waiting for an address from DHCP; not connected yet",
    "connected",
    "the module failed; not connected (wifi on: try again)",
};

static void say_ip(const char *before, uint32_t ip, const char *after)
{
    say("%s%lu.%lu.%lu.%lu%s", before, ip >> 24 & 255, ip >> 16 & 255, ip >> 8 & 255, ip & 255,
        after);
}

void wifi_say_status(void)
{
    struct wifi_status s;

    wifi_status(&s);
    say("Wi-Fi switch %s: %s\n", s.on ? "ON" : "OFF", state_names[s.state]);
    if (s.ssid[0])
        say("network \"%s\"%s\n", s.ssid, s.have_pass ? ", with a password" : ", open");
    if (s.ip) {
        say_ip("IP ", s.ip, "");
        say_ip(", gateway ", s.gateway, "");
        say(", RSSI %d dBm\n", s.rssi);
        say("name %s.local; power save %s\n", s.name, s.power_save ? "on" : "off");
    }
    if (!s.console_on)
        say("console: off\n");
    else if (s.console_client)
        say_ip("console: a client from ", s.console_client, " is in\n");
    else if (s.console_listening)
        say_ip("console: waiting for a client at ", s.ip, ":7050\n");
    else
        say("console: on, port %d once connected%s\n", NETCON_PORT,
            s.console_has_pass ? ", password set" : "");
    if (s.console_on && s.console_listening)
        say("web page: http://%s.local/ or http://%lu.%lu.%lu.%lu/, %d browser(s)\n", s.name,
            s.ip >> 24 & 255, s.ip >> 16 & 255, s.ip >> 8 & 255, s.ip & 255, web_browsers());
    if (!s.tci_on)
        say("TCI: off\n");
    else if (s.console_on && s.tci_listening)
        say("TCI: ws://%s.local:%d/, receive only, %d client(s)\n", s.name, TCI_PORT,
            s.tci_clients);
    else
        say("TCI: on, port %d once connected and with the console\n", TCI_PORT);
    if (s.version[0])
        say("module: %s", s.version);
    if (s.have_mac)
        say(", MAC %02x:%02x:%02x:%02x:%02x:%02x", s.mac[0], s.mac[1], s.mac[2], s.mac[3],
            s.mac[4], s.mac[5]);
    if (s.version[0] || s.have_mac)
        say("\n");
    if (s.msg[0])
        say("last: %s\n", s.msg);
    if (s.scanning)
        say("scanning...\n");
    else if (s.scan_n == 0)
        say("no networks found\n");
    else if (s.scan_n > 0)
        say("networks:\n");
    for (int i = 0; i < s.scan_n; i++)
        say("  %s, %d dBm, channel %d, %s\n", s.scan[i].ssid, s.scan[i].rssi, s.scan[i].channel,
            s.scan[i].secure ? "locked" : "open");
}
