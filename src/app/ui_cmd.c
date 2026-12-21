/* "ui": what the screen shows (ui_cmd.h). In the remote task.
 *
 *   ui main | debug         the radio's screen, the debugging one
 *   ui demo | nodemo        made-up scope data, for screenshots
 *   ui reload [NAME]        the layout from \IC-705\NAME (LAYOUT.JSN)
 *   ui default              the built-in layout (src/ui/layout/main.jsonc)
 *   ui warn                 the PA protection's bubble, 5 s, made-up figures
 *
 * At start-up \IC-705\LAYOUT.JSN, if the card has one, replaces the
 * built-in layout; a file with mistakes leaves it, and says why on the
 * screen and in "log". */
#define LOG_TAG "ui"
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "layout.h"
#include "lib.h"
#include "log.h"
#include "ui_cmd.h"
#include "call_rx.h"
#include "ids.h"
#include "board.h"
#include "adc.h"
#include "dials.h"
#include "keys.h"
#include "call_log.h"
#include "call_ui.h"
#include "mem.h"
#include "scan.h"
#include "voc_cmd.h"
#include "radio.h"
#include "radio_ui.h"
#include "refcal.h"
#include "settings.h"
#include "watchdog.h"
#include "wifi.h"
#include "dvgw.h"
#include "meshcore.h"
#include "menu_ui.h"
#include "../modes/rds.h"     /* (no -Imodes here: not the VFP's) */
#include "../modes/dmr.h"
#include "../modes/pocsag.h"
#include "../modes/aprs.h"
#include "../modes/acars.h"
#include "../modes/vdl2.h"
#include "map_sd.h"

#define LAYOUT_FILE "LAYOUT.JSN"

volatile int ui_request;
volatile int ui_layout_state;
char ui_layout_text[UI_LAYOUT_MAX_TEXT + 1];
char ui_layout_result[96];

/* \IC-705\@name into ui_layout_text, then asks the gui task for it;
 * 0 if asked, else an error code */
static int ask_file(const char *name)
{
    uint32_t cluster, size;
    int r;

    if (!ic705_dir && (r = card_open()))
        return r;
    if ((r = fat_find_in(ic705_dir, name, 0, &cluster, &size)))
        return r;
    if (size > UI_LAYOUT_MAX_TEXT)
        return E_TOOBIG;
    if ((r = fat_load(cluster, size, (uint8_t *)ui_layout_text, UI_LAYOUT_MAX_TEXT)))
        return r;
    ui_layout_text[size] = 0;
    __asm__ volatile("" ::: "memory");  /* the text in place before the flag */
    ui_layout_state = UI_LAYOUT_WANTED;
    return 0;
}

/* the inputs "ui touch|key|dial" and the web page made: the remote and
 * the Wi-Fi task put, the gui task takes */
#define INJECT_N 16
static struct input_event inject[INJECT_N];
static volatile unsigned inject_in, inject_out;

static void inject_put(int type, int id, int value, int x, int y)
{
    taskENTER_CRITICAL();               /* two tasks put */
    if (inject_in - inject_out < INJECT_N) {    /* full: the gui task is not taking them */
        inject[inject_in % INJECT_N] = (struct input_event){ type, id, value, x, y };
        __asm__ volatile("" ::: "memory");  /* the event in place before the count */
        inject_in++;
    }
    taskEXIT_CRITICAL();
}

int ui_inject_get(struct input_event *e)
{
    if (inject_out == inject_in)
        return 0;
    *e = inject[inject_out % INJECT_N];
    __asm__ volatile("" ::: "memory");
    inject_out++;
    return 1;
}

/* a key's or dial's name as typed: case ignored, '_' for a space ("MULTI_push") */
static int same_name(const char *typed, const char *name)
{
    for (; *typed && *name; typed++, name++) {
        char a = *typed == '_' ? ' ' : *typed, b = *name;

        if (a >= 'a' && a <= 'z')
            a -= 32;
        if (b >= 'a' && b <= 'z')
            b -= 32;
        if (a != b)
            return 0;
    }
    return !*typed && !*name;
}

/* "ui touch X Y [MS]" (MS: held that long), "ui key NAME", "ui dial NAME
 * STEPS": 1 if it was one */
static int cmd_inject(int argc, char **argv)
{
    int ok1, ok2;

    if (same_text(argv[0], "touch") && (argc == 3 || argc == 4)) {
        uint32_t x = parse_number(argv[1], 10, &ok1), y = parse_number(argv[2], 10, &ok2);
        uint32_t ms = argc == 4 ? parse_number(argv[3], 10, &ok1) : 0;

        if (!ok1 || !ok2 || x >= LCD_W || y >= LCD_H || ms > 5000)
            return 0;
        inject_put(INPUT_TOUCH, TOUCH_DOWN, 0, x, y);
        if (ms)
            vTaskDelay(pdMS_TO_TICKS(ms));
        inject_put(INPUT_TOUCH, TOUCH_UP, 0, x, y);
        return 1;
    }
    if (same_text(argv[0], "key") && argc == 2) {
        for (int k = KEY_NONE + 1; k < KEY_COUNT; k++)
            if (same_name(argv[1], key_name(k))) {
                inject_put(INPUT_KEY, k, 1, 0, 0);
                inject_put(INPUT_KEY, k, 0, 0, 0);
                return 1;
            }
        return 0;
    }
    if (same_text(argv[0], "dial") && argc == 3) {
        int n = (int)parse_number(argv[2][0] == '-' ? argv[2] + 1 : argv[2], 10, &ok1);

        for (int d = 0; d < DIAL_COUNT; d++)
            if (ok1 && same_name(argv[1], dial_name(d))) {
                inject_put(INPUT_DIAL, d, argv[2][0] == '-' ? -n : n, 0, 0);
                return 1;
            }
        return 0;
    }
    return 0;
}

/* a control from the web page (ui_cmd.h): the panel's touch as it goes,
 * down, moves, up; a key; a dial */
int ui_remote_input(char *line)
{
    static const char *const how[] = { "down", "move", "up" };
    static const int ids[] = { TOUCH_DOWN, TOUCH_MOVE, TOUCH_UP };
    char *argv[4];
    int argc = 0;

    for (char *p = line; *p && argc < 4; ) {
        while (*p == ' ')
            *p++ = 0;
        if (!*p)
            break;
        argv[argc++] = p;
        while (*p && *p != ' ')
            p++;
    }
    if (argc == 4 && same_text(argv[0], "touch")) {
        int ok1, ok2;
        uint32_t x = parse_number(argv[2], 10, &ok1), y = parse_number(argv[3], 10, &ok2);

        if (!ok1 || !ok2 || x >= LCD_W || y >= LCD_H)
            return 0;
        for (int i = 0; i < 3; i++)
            if (same_text(argv[1], how[i])) {
                inject_put(INPUT_TOUCH, ids[i], 0, x, y);
                return 1;
            }
        return 0;
    }
    return argc && (same_text(argv[0], "key") || same_text(argv[0], "dial")) &&
           cmd_inject(argc, argv);
}

static int cmd_ui(int argc, char **argv)
{
    static const char *const names[] = { 0, "main", "debug", "demo", "nodemo", "history" };
    int r;

    if (same_text(argv[0], "touch") || same_text(argv[0], "key") || same_text(argv[0], "dial")) {
        if (!cmd_inject(argc, argv))
            return CMD_USAGE;
        say("ok\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "warn")) {
        radio_ui_warn_test = 1;
        say("ok\n");
        return CMD_OK;
    }
    for (int i = 1; i < (int)(sizeof names / sizeof names[0]); i++)
        if (same_text(argv[0], names[i])) {
            ui_request = i;
            say("ok\n");
            return CMD_OK;
        }
    if (!same_text(argv[0], "reload") && !same_text(argv[0], "default"))
        return CMD_USAGE;
    if (ui_layout_state == UI_LAYOUT_WANTED) {
        say("busy: the last layout is not built yet\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "default")) {
        ui_layout_text[0] = 0;
        __asm__ volatile("" ::: "memory");
        ui_layout_state = UI_LAYOUT_WANTED;
    } else if ((r = ask_file(argc > 1 ? argv[1] : LAYOUT_FILE))) {
        fail("%s: %s", argc > 1 ? argv[1] : LAYOUT_FILE, error_name(r));
        return CMD_OK;
    }
    /* the gui task takes it within 100 ms, and building takes some 10 */
    for (int i = 0; i < 200 && ui_layout_state == UI_LAYOUT_WANTED; i++)
        vTaskDelay(pdMS_TO_TICKS(10));
    if (ui_layout_state == UI_LAYOUT_WANTED)
        say("asked; the gui task has not answered yet\n");
    else
        say("%s\n", ui_layout_result);
    return CMD_OK;
}

/* "call": the digital voice call now (or the last), from the DSP;
 * "call show OFF|LINE|CARD": how the screen shows it (FUNC's CALL) */
static int cmd_call(int argc, char **argv)
{
    static const char *const fields[CALL_T_N] = { 0, "src", "dst", "sfx", "rpt1", "rpt2", "msg", "alias" };
    struct call c;
    uint32_t s = 0;

    if (argc >= 2 && same_text(argv[0], "show")) {
        for (int v = 0; v < CALL_SHOW_N; v++)
            if (same_text(argv[1], call_ui_show_name(v))) {
                call_ui_set_show(v);
                say("ok\n");
                return CMD_OK;
            }
        return CMD_USAGE;
    }
    if (argc)
        return CMD_USAGE;
    for (int i = 0; i < 10 && !(s = call_rx_get(&c)); i++)
        vTaskDelay(1);
    if (!s) {
        say("busy\n");
        return CMD_OK;
    }
    say("call: %s, mode %02X, %u ms, since %u ms\n", c.active ? "active" : "over", c.mode,
        (unsigned)(c.last_ms - c.start_ms), (unsigned)(xTaskGetTickCount() * portTICK_PERIOD_MS - c.last_ms));
    if (c.have_ids)
        say("ids: %u -> %u%s%s%s, x %u %u\n", (unsigned)c.src, (unsigned)c.dst, c.flags & CALL_GROUP ? " group" : "",
            c.flags & CALL_ALL ? " all" : "", c.flags & CALL_CRYPT ? " encrypted" : "", c.x1, c.x2);
    for (int f = 1; f < CALL_T_N; f++)
        if (c.text[f][0])
            say("%s: \"%s\"\n", fields[f], c.text[f]);
    say("words %u, messages %u, bad %u, lost %u, calls %u\n", (unsigned)call_rx_stats.words,
        (unsigned)call_rx_stats.messages, (unsigned)call_rx_stats.bad, (unsigned)call_rx_stats.lost,
        (unsigned)call_rx_stats.calls);
    say("show %s; history %d calls\n", call_ui_show_name(call_ui_show()), call_log_count());
    return CMD_OK;
}

/* "ids [ID]": the ID database, or one ID looked up in it (commands run in
 * the remote task, the card's owner, so the lookup is done here and now) */
static int cmd_ids(int argc, char **argv)
{
    struct ids_info in;
    uint32_t id;
    int ok, r;

    if (argc < 1) {
        ids_report();
        return CMD_OK;
    }
    id = parse_number(argv[0], 10, &ok);
    if (!ok)
        return CMD_USAGE;
    ids_want(id);
    ids_poll();
    r = ids_get(id, &in);
    if (r > 0)
        say("%u: %s, %s, %s, %s, %s\n", (unsigned)id, in.callsign, in.name, in.city, in.state, in.country);
    else
        say("%u: %s\n", (unsigned)id, r ? "not looked up" : "not found");
    return CMD_OK;
}

/* "refcal": the reference's calibration (refcal.h) */
static int cmd_refcal(int argc, char **argv)
{
    if (argc && same_text(argv[0], "start")) {
        refcal_start();
    } else if (argc && same_text(argv[0], "stop")) {
        refcal_stop();
    } else if (argc && same_text(argv[0], "meas")) {
        refcal_measure();               /* about 15 s: "refcal" then shows it (the
                                           remote task must not wait: the watchdog) */
    } else if (argc) {
        return CMD_USAGE;
    }
    say("state %d, %s; at %lu Hz, trim %03x\n", refcal.state, refcal.msg, (unsigned long)radio.hz, radio_ref);
    if (refcal.have)
        say("carrier %d mHz, %d ppb, SNR %d dB; lines -200 %d, -100 %d, +100 %d, +200 %d dB\n",
            refcal.off_mhz, refcal.err_ppb, refcal.snr_db,
            refcal.line_db[0], refcal.line_db[1], refcal.line_db[2], refcal.line_db[3]);
    return CMD_OK;
}

/* "smeter": the S-meter now, the DSP's field and as the screen has it */
/* key [S]: the KEY jack's two ladders for S seconds (default 10), printed when
 * they change: AN4 = tip (dot, straight key), AN5 = ring (dash); the
 * watchdog fed (this is the remote task) */
static int cmd_key(int argc, char **argv)
{
    int ok = 1, s = argc ? (int)parse_number(argv[0], 10, &ok) : 10;
    unsigned d0 = 9999, h0 = 9999;
    TickType_t end;

    if (argc > 1 || !ok || s < 1 || s > 120)
        return CMD_USAGE;
    end = xTaskGetTickCount() + pdMS_TO_TICKS(s * 1000);
    while ((int)(end - xTaskGetTickCount()) > 0) {
        unsigned d = adc_read(4), h = adc_read(5);

        if (d + 8 < d0 || d > d0 + 8 || h + 8 < h0 || h > h0 + 8) {
            say("dot %4u  dash %4u\n", d, h);
            d0 = d;
            h0 = h;
        }
        watchdog_feed();
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return CMD_OK;
}

/* "keyer": the CW keyer's settings (radio.c radio_key; not saved: the
 * KEYER SET page saves them); "keyer NAME V" sets one */
static int cmd_keyer(int argc, char **argv)
{
    static const char *const types[] = { "elec", "bug", "straight" };
    struct radio_keyer *k = &radio_key;
    int ok = 1, v = argc == 2 ? (int)parse_number(argv[1], 10, &ok) : 0;

    if (argc == 2) {
        if (same_text(argv[0], "type")) {
            for (v = 0; v < 3 && !same_text(argv[1], types[v]); v++)
                ;
            if (v == 3)
                return CMD_USAGE;
            k->type = v;
        } else if (same_text(argv[0], "mode") && (same_text(argv[1], "a") || same_text(argv[1], "b")))
            k->iambic_a = same_text(argv[1], "a");
        else if (same_text(argv[0], "rev") || same_text(argv[0], "bkin")) {
            v = same_text(argv[1], "on");
            if (!v && !same_text(argv[1], "off"))
                return CMD_USAGE;
            if (same_text(argv[0], "rev"))
                k->reverse = v;
            else
                k->bkin = v;
        } else if (!ok)
            return CMD_USAGE;
        else if (same_text(argv[0], "wpm") && v >= 6 && v <= 48)
            k->wpm = v;
        else if (same_text(argv[0], "pitch") && v >= 300 && v <= 900)
            k->pitch = v;
        else if (same_text(argv[0], "ratio") && v >= 28 && v <= 45)
            k->ratio10 = v;
        else if (same_text(argv[0], "rise") && v >= 2 && v <= 8)
            k->rise_ms = v;
        else if (same_text(argv[0], "side") && v >= 0 && v <= 100)
            k->side = v;
        else if (same_text(argv[0], "delay") && v >= 20 && v <= 130)
            k->delay10 = v;
        else
            return CMD_USAGE;
    } else if (argc) {
        return CMD_USAGE;
    }
    say("%s, %s, iambic %c, %d WPM, %d Hz, dash 1:%d.%d, rise %d ms, side tone %d%%, BK-IN %s delay %d.%d; "
        "paddle %d\n", types[k->type], k->reverse ? "reversed" : "normal", k->iambic_a ? 'A' : 'B', k->wpm,
        k->pitch, k->ratio10 / 10, k->ratio10 % 10, k->rise_ms, k->side, k->bkin ? "on" : "off",
        k->delay10 / 10, k->delay10 % 10, radio_key_paddle);
    return CMD_OK;
}

static int cmd_pamp(int argc, char **argv)
{
    static const char *const names[RADIO_PREAMPS] = { "P.AMP1", "P.AMP2", "OFF", "ATT" };

    if (argc == 1) {
        int p = -1;

        if (same_text(argv[0], "on") || same_text(argv[0], "1"))
            p = RADIO_PAMP1;
        else if (same_text(argv[0], "2"))
            p = RADIO_PAMP2;
        else if (same_text(argv[0], "off"))
            p = RADIO_PAMP_OFF;
        else if (same_text(argv[0], "att"))
            p = RADIO_ATT;
        else
            return CMD_USAGE;
        radio_want_preamp = p;
        vTaskDelay(pdMS_TO_TICKS(60));
    } else if (argc) {
        return CMD_USAGE;
    }
    say("band %d (%s): %s\n", radio.band, radio_band_is_vuhf() ? "V/UHF" : "HF",
        radio.preamp >= 0 && radio.preamp < RADIO_PREAMPS ? names[radio.preamp] : "?");
    return CMD_OK;
}

static int cmd_smeter(int argc, char **argv)
{
    int m = radio.smeter;

    if (argc == 2 && (same_text(argv[0], "style") || same_text(argv[0], "needle"))) {
        int ok;
        uint32_t v = parse_number(argv[1], 10, &ok);
        struct settings s;

        if (!ok)
            return CMD_USAGE;
        settings_get(&s);
        if (same_text(argv[0], "style") && v <= 3)
            s.smeter_style = (uint8_t)v;
        else if (same_text(argv[0], "needle") && v <= 2)
            s.smeter_needle = (uint8_t)v;
        else
            return CMD_USAGE;
        settings_set(&s);
        say("ok smeter style %u needle %u\n", s.smeter_style, s.smeter_needle);
        return CMD_OK;
    }
    if (argc)
        return CMD_USAGE;
    if (!radio.rx || m < 0) {
        say("no S-meter (receiver not up)\n");
        return CMD_OK;
    }
    say("field %03x, S %d, %d dB over S9; band %d, preamp %d, %lu Hz\n", m, radio_smeter_scaled(m),
        radio_smeter_db(m), radio.band, radio.preamp, (unsigned long)radio.hz);
    return CMD_OK;
}

/* "rds [clear]": WFM's RDS (modes/rds.c), what the station sends and how
 * the decoder does */
static int cmd_rds(int argc, char **argv)
{
    if (argc == 1 && same_text(argv[0], "clear")) {
        rds_clear();
        say("cleared\n");
        return CMD_OK;
    }
    if (argc)
        return CMD_USAGE;
    if (rds.pi >= 0)
        say("PI %04X  PTY %d  TP %d TA %d %s\n", rds.pi, rds.pty, rds.tp, rds.ta, rds.ms ? "music" : "speech");
    else
        say("no PI yet\n");
    say("PS \"%s\"%s\n", rds.ps, rds.ps_have == 15 ? "" : " (not all of it yet)");
    say("RT \"%s\"\n", rds.rt);
    if (rds.ct_valid)
        say("CT %04d-%02d-%02d %02d:%02d local\n", rds.ct_year, rds.ct_mon, rds.ct_day, rds.ct_hour, rds.ct_min);
    {
        int f10 = (int)(rds.freq_hz * 10.0f), c10 = (int)(rds.chip_hz * 10.0f);

        say("%s; %lu samples, %lu bits, blocks %lu good %lu mended %lu bad, %lu groups, %lu syncs; level %d\n",
            rds.synced ? "synced" : "searching", (unsigned long)rds.samples, (unsigned long)rds.bits,
            (unsigned long)rds.blocks_ok, (unsigned long)rds.blocks_fixed, (unsigned long)rds.blocks_bad,
            (unsigned long)rds.groups,
            (unsigned long)rds.syncs, (int)rds.level);
        say("carrier %s%d.%d Hz, chip clock %d.%d Hz, pairing same-sign %d%% / %d%%, %lu flips\n",
            f10 < 0 ? "-" : "+", (f10 < 0 ? -f10 : f10) / 10, (f10 < 0 ? -f10 : f10) % 10,
            c10 / 10, c10 % 10, (int)(rds.same0 * 100), (int)(rds.same1 * 100),
            (unsigned long)rds.align_flips);
        say("after the loop: I %d%%, Q %d%% of the power\n",
            (int)(100 * rds.pi_pow / (rds.pi_pow + rds.pq_pow + 1e-9f)),
            (int)(100 * rds.pq_pow / (rds.pi_pow + rds.pq_pow + 1e-9f)));
    }
    say("groups:");
    for (int i = 0; i < 32; i++)
        if (rds.group_count[i])
            say(" %d%c %lu", i / 2, i & 1 ? 'B' : 'A', (unsigned long)rds.group_count[i]);
    say("\n");
    return CMD_OK;
}

/* a scan, and its list once there: some seconds, the watchdog fed (this
 * is the remote task) */
static void scan_wait(void)
{
    if (!wifi_scan_possible()) {
        say("the module is not running: wifi on first\n");
        return;
    }
    wifi_scan();
    say("scanning...\n");
    for (int i = 0; i < 100 && wifi_scanning(); i++) {     /* at most 10 s */
        watchdog_feed();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* "wifi": the Wi-Fi's state; on, off, a scan, a network to join; the
 * network command line on or off, its password (none given: none);
 * 802.11 power save on or off; TCI on or off */
static int cmd_wifi(int argc, char **argv)
{
    if (argc == 1 && same_text(argv[0], "on"))
        wifi_set_on(1);
    else if (argc == 1 && same_text(argv[0], "off"))
        wifi_set_on(0);
    else if (argc == 1 && same_text(argv[0], "scan"))
        scan_wait();
    else if ((argc == 2 || argc == 3) && same_text(argv[0], "join"))
        wifi_set_network(argv[1], argc == 3 ? argv[2] : "");
    else if (argc == 2 && same_text(argv[0], "console") &&
             (same_text(argv[1], "on") || same_text(argv[1], "off")))
        wifi_set_console(same_text(argv[1], "on"), 0);
    else if ((argc == 2 || argc == 3) && same_text(argv[0], "console") &&
             same_text(argv[1], "pass"))
        wifi_set_console(1, argc == 3 ? argv[2] : "");
    else if (argc == 2 && same_text(argv[0], "tci") &&
             (same_text(argv[1], "on") || same_text(argv[1], "off")))
        wifi_set_tci(same_text(argv[1], "on"));
    else if (argc == 2 && same_text(argv[0], "powersave") &&
             (same_text(argv[1], "on") || same_text(argv[1], "off")))
        wifi_set_power_save(same_text(argv[1], "on"));
    else if (argc)
        return CMD_USAGE;
    wifi_say_status();
    return CMD_OK;
}

/* "mem": memory channels and zones (\IC-705\MEMORY.BIN) */
static int cmd_mem(int argc, char **argv)
{
    int r;

    if (!argc || same_text(argv[0], "list")) {
        int nz = mem_zone_count(), nc = mem_count();
        char zn[MEM_NAME_LEN];
        struct mem_chan c;

        say("MEMORY.BIN: %d zones, %d/%d channels (active %d)\n", nz, nc, MEM_MAX_CHANS,
            mem_active() >= 0 ? mem_active() + 1 : 0);
        for (int z = 0; z < nz; z++) {
            mem_zone_get(z, zn, sizeof zn);
            say("  Z%d: %s\n", z + 1, zn);
        }
        for (int i = 0; i < nc; i++) {
            if (!mem_get(i, &c))
                continue;
            say("  %3d [Z%d] %lu.%05lu MHz %s  %s%s%s\n", i + 1, c.zone + 1,
                (unsigned long)(c.rx_hz / 1000000u), (unsigned long)(c.rx_hz % 1000000u / 10u),
                mem_mode_name(c.mode), c.name, (c.flags & MEM_F_SKIP) ? " [SKIP]" : "",
                (c.flags & MEM_F_RX_ONLY) ? " [RX]" : "");
        }
        return CMD_OK;
    }
    if (same_text(argv[0], "reload")) {
        r = mem_reload();
        if (r)
            say("error: %s: %s\n", MEM_FILE, error_name(r));
        else
            say("ok %d zones, %d channels reloaded\n", mem_zone_count(), mem_count());
        return CMD_OK;
    }
    if (same_text(argv[0], "save")) {
        r = mem_save();
        if (r)
            say("error: %s: %s\n", MEM_FILE, error_name(r));
        else
            say("ok %d zones, %d channels saved\n", mem_zone_count(), mem_count());
        return CMD_OK;
    }
    if (same_text(argv[0], "clear")) {
        mem_clear();
        r = mem_save();
        if (r)
            say("cleared in RAM (save: %s)\n", error_name(r));
        else
            say("ok cleared and saved\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "add")) {
        int z = 0, ok = 1;

        if (argc >= 2)
            z = (int)parse_number(argv[1], 10, &ok) - 1;
        if (!ok || z < 0 || z >= mem_zone_count())
            return CMD_USAGE;
        r = mem_add_current(z);
        if (r < 0)
            say("error: memory full\n");
        else
            say("ok added channel #%d\n", r + 1);
        return CMD_OK;
    }
    if (argc == 2 && (same_text(argv[0], "recall") || same_text(argv[0], "del") ||
                      same_text(argv[0], "skip"))) {
        int ok, idx = (int)parse_number(argv[1], 10, &ok) - 1;

        if (!ok || idx < 0 || idx >= mem_count())
            return CMD_USAGE;
        if (same_text(argv[0], "recall")) {
            if (mem_apply(idx) < 0)
                say("error: cannot tune channel #%d\n", idx + 1);
            else
                say("ok recalled channel #%d\n", idx + 1);
        } else if (same_text(argv[0], "del")) {
            mem_delete(idx);
            say("ok deleted channel #%d\n", idx + 1);
        } else {
            int sk = mem_toggle_skip(idx);
            say("ok channel #%d skip %s\n", idx + 1, sk ? "on" : "off");
        }
        return CMD_OK;
    }
    return CMD_USAGE;
}

/* "scan": memory/zone and VFO range scanner */
static int cmd_scan(int argc, char **argv)
{
    if (!argc || same_text(argv[0], "status")) {
        say("scan: %s, resume %s, sq %d dB, hits %lu",
            scan.kind == SCAN_MEM ? "MEM" : scan.kind == SCAN_VFO ? "VFO" : "OFF",
            scan_resume_name(scan.resume), scan.sq_db, (unsigned long)scan.hits);
        if (scan.kind == SCAN_MEM)
            say(", zone %d, ch #%d%s", scan.zone + 1, scan.chan_idx + 1, scan.paused ? " (PAUSED)" : "");
        else if (scan.kind == SCAN_VFO)
            say(", %lu..%lu Hz step %lu%s", (unsigned long)scan.vfo_lo, (unsigned long)scan.vfo_hi,
                (unsigned long)scan.vfo_step, scan.paused ? " (PAUSED)" : "");
        say("\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "stop")) {
        scan_stop();
        say("ok stopped\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "skip")) {
        scan_skip_current();
        say("ok skipped\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "mem") || same_text(argv[0], "dv")) {
        int z = -1, ok = 1;

        if (argc >= 2)
            z = (int)parse_number(argv[1], 10, &ok) - 1;
        if (!ok)
            return CMD_USAGE;
        if (scan_start_mem(z, same_text(argv[0], "dv")) < 0)
            say("error: no scannable channels\n");
        else
            say("ok scanning memories\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "vfo") && argc >= 4) {
        int ok1, ok2, ok3;
        uint32_t lo = parse_number(argv[1], 10, &ok1);
        uint32_t hi = parse_number(argv[2], 10, &ok2);
        uint32_t st = parse_number(argv[3], 10, &ok3);

        if (!ok1 || !ok2 || !ok3)
            return CMD_USAGE;
        if (scan_start_vfo(lo, hi, st, radio.mode) < 0)
            say("error: invalid VFO range\n");
        else
            say("ok scanning VFO %lu..%lu Hz\n", (unsigned long)lo, (unsigned long)hi);
        return CMD_OK;
    }
    return CMD_USAGE;
}

static int cmd_dvgw(int argc, char **argv)
{
    if (argc == 0 || same_text(argv[0], "status")) {
        struct dvgw_status s;

        dvgw_status_get(&s);
        say("dvgw: %s", dvgw_state_name(s.state));
        if (s.active_idx >= 0) {
            say(" #%d [%s] %s (%s:%u)", s.active_idx + 1, dvgw_proto_name(s.proto),
                s.name, s.host, (unsigned)s.port);
            if (s.proto == DVGW_DMR && s.tg)
                say(" TG %lu", (unsigned long)s.tg);
            else if (s.proto == DVGW_M17 || s.proto == DVGW_DCS)
                say(" mod %c", s.module ? s.module : 'C');
        }
        say("\n");
        if (s.msg[0])
            say("  msg: %s\n", s.msg);
        if (s.talker[0] || s.rx_pkts)
            say("  rx: %s  talker=%s  target=%s  pkts=%lu  frames=%lu\n",
                s.talking ? "ACTIVE" : "idle", s.talker[0] ? s.talker : "-",
                s.target[0] ? s.target : "-", (unsigned long)s.rx_pkts, (unsigned long)s.rx_frames);
        return CMD_OK;
    }
    if (same_text(argv[0], "list")) {
        int n = dvgw_count();

        for (int i = 0; i < n; i++) {
            struct dvgw_entry e;

            if (!dvgw_get(i, &e))
                continue;
            say("  %d: [%s] %s  %s:%u", i + 1, dvgw_proto_name(e.proto), e.name,
                e.host, (unsigned)e.port);
            if (e.proto == DVGW_DMR && e.tg)
                say("  TG %lu", (unsigned long)e.tg);
            else if (e.proto == DVGW_M17 || e.proto == DVGW_DCS)
                say("  mod %c", e.module ? e.module : 'C');
            say("\n");
        }
        return CMD_OK;
    }
    if (same_text(argv[0], "connect") && argc >= 2) {
        int ok = 1;
        int n = (int)parse_number(argv[1], 10, &ok);

        if (!ok || n < 1 || n > dvgw_count())
            return CMD_USAGE;
        dvgw_connect(n - 1);
        say("ok connecting preset #%d\n", n);
        return CMD_OK;
    }
    if (same_text(argv[0], "tg") && argc >= 2) {
        int ok = 1;
        uint32_t tg = parse_number(argv[1], 10, &ok);

        if (!ok || !tg || tg > 16777215u)
            return CMD_USAGE;
        if (dvgw_set_tg(tg) < 0)
            say("error: no DMR preset configured\n");
        else
            say("ok tuning DMR TG %lu\n", (unsigned long)tg);
        return CMD_OK;
    }
    if (same_text(argv[0], "mod") && argc >= 2 && argv[1][0]) {
        if (dvgw_set_module(argv[1][0]) < 0)
            return CMD_USAGE;
        say("ok module %c\n", argv[1][0]);
        return CMD_OK;
    }
    if (same_text(argv[0], "tx") && argc >= 2) {
        int on = same_text(argv[1], "on") || same_text(argv[1], "1");
        dvgw_tx_set(on);
        say("ok dvgw tx %s (0W RF)\n", on ? "ON" : "OFF");
        return CMD_OK;
    }
    if (same_text(argv[0], "stop") || same_text(argv[0], "off")) {
        dvgw_disconnect();
        say("ok disconnected\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "reload")) {
        dvgw_request_reload();
        say("ok reloading %s\n", DVGW_FILE);
        return CMD_OK;
    }
    if (same_text(argv[0], "save")) {
        dvgw_request_save();
        say("ok saving %s\n", DVGW_FILE);
        return CMD_OK;
    }
    return CMD_USAGE;
}

static int cmd_station(int argc, char **argv)
{
    struct settings s;

    settings_get(&s);
    if (argc == 0) {
        say("station: call=%s dmr=%lu p25=%lu nxdn=%u\n",
            s.my_call[0] ? s.my_call : "-", (unsigned long)s.dmr_id,
            (unsigned long)s.p25_id, (unsigned)s.nxdn_id);
        return CMD_OK;
    }
    for (int i = 0; i + 1 < argc; i += 2) {
        if (same_text(argv[i], "call")) {
            int n = 0;
            while (argv[i + 1][n] && n < 8) {
                char c = argv[i + 1][n];
                if (c >= 'a' && c <= 'z') c -= 32;
                s.my_call[n++] = c;
            }
            s.my_call[n] = 0;
        } else if (same_text(argv[i], "dmr")) {
            int ok = 1;
            uint32_t v = parse_number(argv[i + 1], 10, &ok);
            if (!ok || v > 16776415u) return CMD_USAGE;
            s.dmr_id = v;
        } else if (same_text(argv[i], "p25")) {
            int ok = 1;
            uint32_t v = parse_number(argv[i + 1], 10, &ok);
            if (!ok || v > 16777215u) return CMD_USAGE;
            s.p25_id = v;
        } else if (same_text(argv[i], "nxdn")) {
            int ok = 1;
            uint32_t v = parse_number(argv[i + 1], 10, &ok);
            if (!ok || v > 65519u) return CMD_USAGE;
            s.nxdn_id = (uint16_t)v;
        } else {
            return CMD_USAGE;
        }
    }
    settings_set(&s);
    say("ok station: call=%s dmr=%lu p25=%lu nxdn=%u\n",
        s.my_call[0] ? s.my_call : "-", (unsigned long)s.dmr_id,
        (unsigned long)s.p25_id, (unsigned)s.nxdn_id);
    return CMD_OK;
}

static int cmd_dmr(int argc, char **argv)
{
    if (argc >= 2 && same_text(argv[0], "lead")) {
        int ok = 1;
        uint32_t v = parse_number(argv[1], 10, &ok);

        if (!ok || v > 180u)
            return CMD_USAGE;
        dmr_tx_lead_ms = (int)v;
    } else if (argc >= 2 && same_text(argv[0], "tdma")) {
        if (same_text(argv[1], "on") || same_text(argv[1], "1"))
            dmr_tx_tdma_gate = 1;
        else if (same_text(argv[1], "off") || same_text(argv[1], "0"))
            dmr_tx_tdma_gate = 0;
        else
            return CMD_USAGE;
    } else if (argc != 0) {
        return CMD_USAGE;
    }
    uint32_t age = dmr_bs_age_ms();
    say("dmr: lead=%d ms tdma=%s ts=TS%d tx_cc=%d bs_run=%lu bs_cc=%d bs_age=%lu ms\n",
        dmr_tx_lead_ms, dmr_tx_tdma_gate ? "on" : "off",
        dmr_tx_timeslot() + 1, dmr_tx_cc(),
        (unsigned long)dmr_bs_run(), dmr_bs_cc(),
        (unsigned long)(age == 0xFFFFFFFFu ? 999999u : age));
    return CMD_OK;
}

static int cmd_pocsag(int argc, char **argv)
{
    if (argc >= 1 && same_text(argv[0], "clear")) {
        pocsag_msg_clear();
        say("pocsag cleared\n");
        return CMD_OK;
    }
    int n = pocsag_msg_count();
    say("pocsag: syncs=%lu words=%lu bad=%lu alpha=%lu dropped=%lu stored=%d\n",
        (unsigned long)pocsag_stats.syncs, (unsigned long)pocsag_stats.words,
        (unsigned long)pocsag_stats.bad_bch, (unsigned long)pocsag_stats.msgs_alpha,
        (unsigned long)pocsag_stats.msgs_dropped, n);
    for (int i = 0; i < n; i++) {
        struct pocsag_msg m;
        if (pocsag_msg_get(i, &m))
            say("  #%d [%07lu %ub F%u] %s\n", i + 1, (unsigned long)m.ric,
                (unsigned)m.baud, (unsigned)m.func, m.text);
    }
    return CMD_OK;
}

static int cmd_aprs(int argc, char **argv)
{
    if (argc >= 1 && same_text(argv[0], "clear")) {
        aprs_clear();
        say("aprs cleared\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "reload")) {
        map_sd_reload();
        say("aprs map reload requested\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "map")) {
        menu_ui_open_aprs();
        say("ok\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "tx")) {
        if (radio.mode != RADIO_APRS)
            radio_request(radio.hz ? radio.hz : 144800000u, RADIO_APRS);
        radio_want_tx = 3;
        say("aprs beacon tx requested\n");
        return CMD_OK;
    }
    if (argc >= 2 && same_text(argv[0], "audio")) {
        aprs_audio_mon = (same_text(argv[1], "on") || same_text(argv[1], "1")) ? 1 : 0;
        say("aprs audio %s\n", aprs_audio_mon ? "on" : "off");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "test")) {
        int ok = voc_aprs_self_test();
        say("aprs loopback self-test: %s (rx_frames=%lu rx_pos=%lu stations=%d)\n",
            ok ? "PASS" : "FAIL", (unsigned long)aprs_stats.rx_frames,
            (unsigned long)aprs_stats.rx_pos, aprs_station_count());
        return CMD_OK;
    }
    struct map_info mi;
    map_sd_get_info(&mi);
    int n = aprs_station_count();
    say("aprs: rx=%lu crc_bad=%lu pos=%lu tx=%lu stations=%d | map: %s (%u tiles, Z%u..%u)\n",
        (unsigned long)aprs_stats.rx_frames, (unsigned long)aprs_stats.rx_crc_bad,
        (unsigned long)aprs_stats.rx_pos, (unsigned long)aprs_stats.tx_beacons, n,
        mi.ready ? "MAP.BIN OK" : "none", (unsigned)mi.n_tiles,
        (unsigned)mi.min_zoom, (unsigned)mi.max_zoom);
    for (int i = 0; i < n; i++) {
        struct aprs_station st;
        if (aprs_station_get(i, &st)) {
            say("  #%d %s pos=%d (%ld,%ld) cnt=%u %s\n", i + 1, st.call, st.has_pos,
                (long)st.lat_e6, (long)st.lon_e6, (unsigned)st.rx_count, st.comment);
        }
    }
    return CMD_OK;
}

static int cmd_acars(int argc, char **argv)
{
    if (argc >= 1 && same_text(argv[0], "clear")) {
        acars_clear();
        say("acars cleared\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "map")) {
        menu_ui_open_acars();
        say("ok\n");
        return CMD_OK;
    }
    if (argc >= 2 && same_text(argv[0], "audio")) {
        acars_audio_mon = (same_text(argv[1], "on") || same_text(argv[1], "1")) ? 1 : 0;
        say("acars audio %s\n", acars_audio_mon ? "on" : "off");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "test")) {
        int rc = voc_acars_self_test();
        say("acars loopback self-test: %s (rc=%d rx=%lu fixed=%lu pos=%lu msgs=%d)\n",
            rc == 0 ? "PASS" : "FAIL", rc,
            (unsigned long)acars_stats.rx_frames, (unsigned long)acars_stats.rx_fixed,
            (unsigned long)acars_stats.rx_pos, acars_msg_count());
        return CMD_OK;
    }
    int n = acars_msg_count();
    say("acars: rx=%lu crc_bad=%lu fixed=%lu pos=%lu craft=%d msgs=%d audio=%s\n",
        (unsigned long)acars_stats.rx_frames, (unsigned long)acars_stats.rx_crc_bad,
        (unsigned long)acars_stats.rx_fixed, (unsigned long)acars_stats.rx_pos,
        acars_craft_count(), n, acars_audio_mon ? "on" : "off");
    for (int i = 0; i < n && i < 10; i++) {
        struct acars_msg m;
        if (acars_msg_get(i, &m))
            say("  #%d [%s] %s/%s (%s) pos=%d: %s\n", i + 1,
                m.src == AV_SRC_VDL2 ? "VDL2" : (m.src == AV_SRC_GSIF ? "GSIF" : "ACARS"),
                m.reg[0] ? m.reg : "-", m.flight[0] ? m.flight : "-",
                m.label, m.has_pos, m.text);
    }
    return CMD_OK;
}

static int cmd_vdl2(int argc, char **argv)
{
    if (argc >= 1 && same_text(argv[0], "clear")) {
        acars_clear();
        say("vdl2/acars cleared\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "map")) {
        menu_ui_open_acars();
        say("ok\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "test")) {
        int rc = voc_vdl2_self_test();
        say("vdl2 loopback self-test: %s (rc=%d pre=%lu hdr=%lu rs_ok=%lu rs_fix=%lu avlc=%lu acars=%lu)\n",
            rc == 0 ? "PASS" : "FAIL", rc,
            (unsigned long)vdl2_stats.preambles, (unsigned long)vdl2_stats.hdr_ok,
            (unsigned long)vdl2_stats.rs_ok, (unsigned long)vdl2_stats.rs_fixed,
            (unsigned long)vdl2_stats.avlc_ok, (unsigned long)vdl2_stats.acars_ok);
        return CMD_OK;
    }
    say("vdl2: pre=%lu hdr_ok=%lu hdr_bad=%lu rs_ok=%lu rs_fix=%lu rs_bad=%lu avlc=%lu avlc_bad=%lu acars=%lu\n",
        (unsigned long)vdl2_stats.preambles, (unsigned long)vdl2_stats.hdr_ok,
        (unsigned long)vdl2_stats.hdr_bad, (unsigned long)vdl2_stats.rs_ok,
        (unsigned long)vdl2_stats.rs_fixed, (unsigned long)vdl2_stats.rs_bad,
        (unsigned long)vdl2_stats.avlc_ok, (unsigned long)vdl2_stats.avlc_bad,
        (unsigned long)vdl2_stats.acars_ok);
    return CMD_OK;
}

static int cmd_meshcore(int argc, char **argv)
{
    if (argc >= 2 && same_text(argv[0], "host")) {
        uint16_t port = 5000;
        if (argc >= 3) {
            unsigned v = 0;
            for (const char *p = argv[2]; *p >= '0' && *p <= '9'; p++)
                v = v * 10u + (unsigned)(*p - '0');
            if (v > 0 && v <= 65535u) port = (uint16_t)v;
        }
        meshcore_set_target(argv[1], port);
        say("meshcore target: %s:%u\n", argv[1], (unsigned)port);
        return CMD_OK;
    }
    if (argc >= 1 && (same_text(argv[0], "on") || same_text(argv[0], "off"))) {
        int on = same_text(argv[0], "on");
        meshcore_connect(on);
        say("meshcore %s\n", on ? "on" : "off");
        return CMD_OK;
    }
    if (argc >= 2 && same_text(argv[0], "send")) {
        char buf[MC_TEXT_MAX];
        int o = 0;
        for (int i = 1; i < argc && o < MC_TEXT_MAX - 2; i++) {
            if (i > 1) buf[o++] = ' ';
            for (const char *p = argv[i]; *p && o < MC_TEXT_MAX - 1; p++)
                buf[o++] = *p;
        }
        buf[o] = 0;
        meshcore_send_channel((uint8_t)meshcore_active_channel(), buf);
        say("meshcore tx queued (ch %d): %s\n", meshcore_active_channel(), buf);
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "discover")) {
        meshcore_discover();
        say("meshcore 0-hop nearby discovery started (CTL 0x80 + contacts/ch sync)\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "nearby")) {
        int n = meshcore_nearby_count();
        int rem = meshcore_discover_remaining_s();
        say("meshcore nearby: %d (scan %ds)\n", n, rem);
        for (int i = 0; i < n; i++) {
            struct mc_nearby nb;
            if (!meshcore_nearby_get(i, &nb)) continue;
            const char *tk = nb.type == MC_TYPE_REPEATER ? "RELAIS" :
                             nb.type == MC_TYPE_ROOM ? "SALON" :
                             nb.type == MC_TYPE_SENSOR ? "CAPTEUR" : "CHAT";
            say("  %d: %s | %s | %ddBm | RX:%ddB TX:%ddB\n",
                i, nb.name, tk, (int)nb.rssi,
                (int)(nb.snr_in_x4 / 4), (int)(nb.snr_out_x4 / 4));
        }
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "ch")) {
        if (argc >= 3 && same_text(argv[1], "add")) {
            int slot = meshcore_add_hashtag_channel(argv[2]);
            say("meshcore channel added at slot %d\n", slot);
            return CMD_OK;
        }
        if (argc >= 3 && same_text(argv[1], "priv")) {
            char hex[36];
            int slot = meshcore_add_private_channel(argv[2], hex, sizeof hex);
            if (slot >= 0)
                say("meshcore private channel added at slot %d: %s [%s]\n", slot, argv[2], hex);
            else
                say("failed to create private channel\n");
            return CMD_OK;
        }
        if (argc >= 5 && same_text(argv[1], "set")) {
            int idx = 0;
            for (const char *d = argv[2]; *d >= '0' && *d <= '9'; d++)
                idx = idx * 10 + (*d - '0');
            const char *name = argv[3];
            const char *hex = argv[4];
            uint8_t sec[16];
            int ok = (argv[2][0] >= '0' && argv[2][0] <= '9' && idx >= 0 && idx < MC_MAX_CHANNELS);
            for (int i = 0; i < 16 && ok; i++) {
                char a = hex[i * 2], b = hex[i * 2 + 1];
                int ha = (a >= '0' && a <= '9') ? (a - '0') :
                         (a >= 'a' && a <= 'f') ? (a - 'a' + 10) :
                         (a >= 'A' && a <= 'F') ? (a - 'A' + 10) : -1;
                int hb = (b >= '0' && b <= '9') ? (b - '0') :
                         (b >= 'a' && b <= 'f') ? (b - 'a' + 10) :
                         (b >= 'A' && b <= 'F') ? (b - 'A' + 10) : -1;
                if (ha < 0 || hb < 0) ok = 0;
                else sec[i] = (uint8_t)((ha << 4) | hb);
            }
            if (!ok) {
                say("usage: meshcore ch set 0..15 NAME 32HEXCHARS\n");
                return CMD_USAGE;
            }
            meshcore_set_channel(idx, name, sec);
            say("meshcore channel %d set: %s\n", idx, name);
            return CMD_OK;
        }
        if (argc >= 3 && same_text(argv[1], "del")) {
            int idx = 0;
            for (const char *d = argv[2]; *d >= '0' && *d <= '9'; d++)
                idx = idx * 10 + (*d - '0');
            if (argv[2][0] >= '0' && argv[2][0] <= '9' && meshcore_del_channel(idx) == 0)
                say("meshcore channel %d cleared\n", idx);
            else
                say("cannot delete channel %d (valid 1..%d)\n", idx, MC_MAX_CHANNELS - 1);
            return CMD_OK;
        }
        if (argc >= 2 && argv[1][0] >= '0' && argv[1][0] <= '9') {
            int idx = 0;
            for (const char *d = argv[1]; *d >= '0' && *d <= '9'; d++)
                idx = idx * 10 + (*d - '0');
            if (idx >= 0 && idx < MC_MAX_CHANNELS) {
                meshcore_set_active_channel(idx);
                char cname[MC_NAME_MAX];
                meshcore_channel_name((uint8_t)idx, cname, sizeof cname);
                say("meshcore active channel: [%d] %s\n", idx, cname);
                return CMD_OK;
            }
        }
        for (int i = 0; i < MC_MAX_CHANNELS; i++) {
            struct mc_channel ch;
            if (meshcore_channel_get(i, &ch) && ch.active) {
                char hex[33];
                static const char hx[] = "0123456789abcdef";
                for (int k = 0; k < 16; k++) {
                    hex[k * 2]     = hx[ch.secret[k] >> 4];
                    hex[k * 2 + 1] = hx[ch.secret[k] & 15];
                }
                hex[32] = 0;
                say("  ch %d%s: %s [%s]\n", i, i == meshcore_active_channel() ? " *" : "", ch.name, hex);
            }
        }
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "nodes")) {
        int n = meshcore_contact_count();
        say("meshcore nodes: %d\n", n);
        for (int i = 0; i < n; i++) {
            struct mc_contact c;
            if (!meshcore_contact_get(i, &c)) continue;
            const char *tk = c.type == MC_TYPE_REPEATER ? "RELAIS" :
                             c.type == MC_TYPE_ROOM ? "SALON" :
                             c.type == MC_TYPE_SENSOR ? "CAPTEUR" : "CHAT";
            if (c.has_pos)
                say("  %d: %s | %s | hops=%u | %ld,%ld\n", i, c.name, tk,
                    (unsigned)c.path_len, (long)c.lat_e6, (long)c.lon_e6);
            else
                say("  %d: %s | %s | hops=%u\n", i, c.name, tk, (unsigned)c.path_len);
        }
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "msgs")) {
        int n = meshcore_msg_count();
        say("meshcore msgs: %d\n", n);
        for (int i = 0; i < n && i < MC_LOG_KEEP; i++) {
            struct mc_msg m;
            if (!meshcore_msg_get(i, &m)) continue;
            char cname[MC_NAME_MAX];
            if (m.is_channel) meshcore_channel_name(m.channel_idx, cname, sizeof cname);
            else format(cname, sizeof cname, "DM");
            say("  [%s %ddB] %s: %s\n", cname, (int)(m.snr_x4 / 4), m.sender, m.text);
        }
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "advert")) {
        meshcore_send_advert();
        say("meshcore advert queued\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "sync")) {
        meshcore_sync();
        say("meshcore sync requested\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "clear")) {
        meshcore_clear();
        say("meshcore cleared\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "open")) {
        menu_ui_open_meshcore();
        say("ok\n");
        return CMD_OK;
    }
    if (argc >= 1 && same_text(argv[0], "test")) {
        int rc = meshcore_self_test();
        say("meshcore protocol self-test: %s (rc=%d ch=%d nodes=%d msgs=%d)\n",
            rc == 0 ? "PASS" : "FAIL", rc, meshcore_channel_count(),
            meshcore_contact_count(), meshcore_msg_count());
        return CMD_OK;
    }
    struct mc_status s;
    meshcore_get_status(&s);
    say("meshcore: state=%d target=%s:%u self='%s' freq=%lu SF%u batt=%umV ch=%d/%d nodes=%d nearby=%d rx=%lu tx=%lu frames=%lu (%s)\n",
        (int)s.state, s.host, (unsigned)s.port, s.self_name,
        (unsigned long)s.freq_hz, (unsigned)s.sf, (unsigned)s.batt_mv,
        (int)s.active_ch, meshcore_channel_count(),
        meshcore_contact_count(), meshcore_nearby_count(),
        (unsigned long)s.rx_msgs, (unsigned long)s.tx_msgs,
        (unsigned long)s.rx_frames, s.info);
    return CMD_OK;
}

const struct remote_command ui_commands[] = {
    { "ui", "main|debug|demo|nodemo|history|reload [NAME]|default|warn|touch X Y [MS]|key NAME|dial NAME N", 1,
      "the screen; made-up scope data; the layout file; inputs as if from the panel", cmd_ui },
    { "mem", "[list|reload|save|clear|add [Z]|recall N|del N|skip N]", 0,
      "memory channels and zones (\\IC-705\\MEMORY.BIN, mem.c)", cmd_mem },
    { "scan", "[mem [Z]|dv [Z]|vfo LO_HZ HI_HZ STEP_HZ|stop|skip|status]", 0,
      "memory/zone or VFO range scanner (scan.c)", cmd_scan },
    { "call", "[show OFF|LINE|CARD]", 0, "the digital voice call now, or the last (drivers/call_rx.c); how it shows", cmd_call },
    { "refcal", "[start|stop|meas]", 0, "the reference's calibration; meas: a carrier near here, measured (refcal.c)", cmd_refcal },
    { "key", "[S]", 0, "the KEY jack's dot and dash ladders (AN4, AN5) for S seconds", cmd_key },
    { "keyer", "[type elec|bug|straight|mode a|b|rev|bkin on|off|wpm|pitch|ratio|rise|side|delay N]", 0, "the CW keyer's settings, not saved (radio.c radio_key)", cmd_keyer },
    { "smeter", "[style 0..3|needle 0..2]", 0, "the S-meter: reading, or set style (0 Icom, 1..3 TS-990S Ivory/Amber/Night)", cmd_smeter },
    { "pamp", "[on|off|1|2|att]", 0, "preamp / attenuator (HF: 1/2/off/att, V/UHF: on/off)", cmd_pamp },
    { "rds", "[clear]", 0, "WFM's RDS: the station's PI, PTY, PS name, radio text, time; the decoder's state (modes/rds.c)", cmd_rds },
    { "wifi", "[on|off|scan|join SSID [PW]|console on|off|pass [PW]|powersave on|off|tci on|off]", 0, "Wi-Fi: its state; on or off, a scan, a network to join; the command line on TCP port 7050, its password; 802.11 power save; receive-only TCI on port 40001 (wifi/wifi.c)", cmd_wifi },
    { "dvgw", "[list|connect N|tg NUM|mod A..Z|tx on|off|stop|status|reload|save]", 0, "Wi-Fi MMDVM/Pi-Star RX+TX (0W RF): DMR, YSF, D-STAR, M17, P25, NXDN (\\IC-705\\DVGW.TXT)", cmd_dvgw },
    { "station", "[call CALL] [dmr ID] [p25 ID] [nxdn ID]", 0, "read or set My Station callsign and digital IDs (SETTINGS.BIN)", cmd_station },
    { "dmr", "[lead MS|tdma on|off]", 0, "DMR repeater timing: lead-time compensation (0..180 ms), TDMA RF gating, BS downlink status", cmd_dmr },
    { "pocsag", "[clear]", 0, "POCSAG 512/1200/2400 clear alphanumeric messages and decoder stats", cmd_pocsag },
    { "aprs", "[clear|tx|test|reload|map|audio on|off]", 0, "APRS 1200 baud RX/TX stations, audio monitor, self-test, and offline OSM MAP.BIN", cmd_aprs },
    { "acars", "[clear|test|map|audio on|off]", 0, "ACARS VHF AM MSK 2400 bps RX decoder, aircraft map, and loopback self-test", cmd_acars },
    { "vdl2", "[clear|test|map]", 0, "VDL2 D8PSK 31.5 kbps (RS+AVLC+ACARS) RX decoder and loopback self-test", cmd_vdl2 },
    { "meshcore", "[host IP [PORT]|on|off|ch [N|add #NOM]|send MSG|discover|advert|sync|clear|test|open]", 0, "MeshCore Companion Wi-Fi (Heltec V3 TCP 5000) multi-channel RX/TX, discovery and OSM map", cmd_meshcore },
    { "ids", "[ID]", 0, "the ID database, " IDS_FILE ", or an ID in it (ids.c)", cmd_ids },
    { "voc", "bench [N]|rx [clear]|frames [FIRST [N]]|play on|off|test|link [clear]", 1, "the vocoders on the ARM (all of them): bench, the frames received, the sound to the DSP, self-tests; the modes on the ARM (link) (voc_cmd.c)", cmd_voc },
};
const int ui_n_commands = sizeof ui_commands / sizeof ui_commands[0];

void ui_cmd_started(void)
{
    int r = ask_file(LAYOUT_FILE);

    if (r && r != E_NOFILE)
        LOGW("layout: %s: %s", LAYOUT_FILE, error_name(r));
}
