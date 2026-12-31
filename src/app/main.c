/* APP.BIN with LVGL on FreeRTOS: a debugging screen while the DSP starts,
 * then the radio's main screen (radio_ui.c, the widgets in src/ui); the
 * backlight from the light sensor, POWER held for 1 s switches off,
 * remote access over USB while it runs ("ui main|debug" switches screens).
 *
 *   gui     (priority 2)  every LVGL call, the LCD and the backlight
 *   power   (priority 3)  the POWER key, switching off; the small encoders
 *   remote  (priority 1)  USB, the command line, the SD card, the watchdog
 *                         (src/rtos/remote_task.c)
 *   dsp     (priority 1)  at start: the FPGA and the main DSP
 *                         (drivers/dsp.c, docs/ic705/DSP_BOOT.md), then the
 *                         WFM broadcast receiver (drivers/radio.c): what the
 *                         dials and "fm" ask for
 *
 * If it hangs or faults, BOOT.BIN comes back in remote mode with why on
 * its screen (src/rtos/watchdog.c). */
#define LOG_TAG "app"
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "charger.h"
#include "dials.h"
#include "dsp.h"
#include "input.h"
#include "irq.h"
#include "lcd.h"
#include "lib.h"
#include "log.h"
#include "menu_ui.h"
#include "lv_port.h"
#include "power.h"
#include "radio.h"
#include "bt.h"
#include "gps.h"
#include "refcal.h"
#include "radio_ui.h"
#include "remote.h"
#include "remote_task.h"
#include "scope_rx.h"
#include "play_tx.h"
#include "voc_cmd.h"
#include "ui_cmd.h"
#include "call_rx.h"
#include "ids.h"
#include "call_log.h"
#include "call_ui.h"
#include "mem.h"
#include "map_sd.h"
#include "../modes/ft8.h"
#include "scan.h"
#include "dsp_files.h"
#include "settings.h"
#include "sublink.h"
#include "usb.h"
#include "watchdog.h"
#include "wifi.h"
#include "dvgw.h"
#include "meshcore.h"
#include "netcon.h"
#include "web.h"
#include "../modes/rds.h"     /* (no -Imodes here: not the VFP's) */
#include "../modes/tetra.h"

#define APP_NAME "IC-705 LVGL 0.2 (FreeRTOS " tskKERNEL_VERSION_NUMBER ", LVGL 9.2.2)"

#define C_BG     0x10141C
#define C_WHITE  0xEBEBEB
#define C_GREY   0x96A0AF
#define C_ACCENT 0xFFC83C
#define C_GREEN  0x78DC78
#define C_RED    0xFF5A5A

static struct {                         /* for "info" */
    volatile uint32_t frames, worst_ms, flush_ms, first_us;
} stats;

/* ----------------------------------------------------------------- gui */

static lv_obj_t *label(lv_obj_t *parent, int x, int y, const lv_font_t *font, uint32_t colour,
                       const char *text)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_label_set_text(l, text);
    return l;
}

/* The inputs: keys and touch into the log, every one onto the debugging
 * screen (@key: the last key or touch, @dials: the dials' totals), touch to
 * LVGL, dials and keys to the main screen when it shows (radio_ui.c) */
static void show_input(lv_obj_t *key, lv_obj_t *dials)
{
    static int turned[DIAL_COUNT];
    struct input_event e;
    int turned_now = 0;

    while (input_get(&e) || ui_inject_get(&e)) {       /* the panel's, then the console's */
        radio_ui_input(&e);
        switch (e.type) {
        case INPUT_KEY:
            log_write(LOG_DEBUG, "input", "key %s %s", input_name(&e), e.value ? "down" : "up");
            lv_label_set_text_fmt(key, "Key:  %s  %s", input_name(&e), e.value ? "down" : "up");
            break;
        case INPUT_DIAL:
            turned[e.id] += e.value;
            turned_now = 1;
            break;
        case INPUT_TOUCH:
            if (e.id != TOUCH_MOVE)
                log_write(LOG_DEBUG, "input", "%s %u, %u", input_name(&e), e.x, e.y);
            lv_label_set_text_fmt(key, "Key:  %s  %u, %u", input_name(&e), e.x, e.y);
            lv_port_touch(e.id != TOUCH_UP, e.x, e.y);
            break;
        }
    }
    if (turned_now)
        lv_label_set_text_fmt(dials, "Dials:  MAIN %+d   PBT %+d   AF %+d   MULTI %+d",
                              turned[DIAL_MAIN], turned[DIAL_PBT], turned[DIAL_AF],
                              turned[DIAL_MULTI]);
}

static void gui_task(void *arg)
{
    static const uint32_t note_colours[] = { 0, C_ACCENT, C_GREEN, C_RED };
    static const uint32_t dsp_colours[] = { C_GREY, C_ACCENT, C_GREEN, C_RED };
    lv_obj_t *scr, *debug_scr, *rule, *uptime, *link, *dials, *key, *usb, *note, *dsp[DSP_LINES], *fm;
    uint32_t fm_hz = 0;
    int fm_volume = -1;
    uint32_t dsp_seq = 0;
    enum usb_state shown = USB_OPEN + 1;
    TickType_t last = xTaskGetTickCount();
    uint32_t tenths = 0;
    unsigned received = 0;
    char text[56];
    int kind;

    lv_port_init();
    scr = debug_scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    /* a debugging screen: the board's state, then the DSP start-up */
    label(scr, 24, 10, &lv_font_montserrat_28, C_WHITE, "IC-705  LVGL");
    uptime = label(scr, 300, 18, &lv_font_montserrat_14, C_ACCENT, "Uptime:  00:00:00");
    rule = lv_obj_create(scr);
    lv_obj_set_pos(rule, 24, 48);
    lv_obj_set_size(rule, LCD_W - 48, 2);
    lv_obj_set_style_bg_color(rule, lv_color_hex(C_GREY), 0);
    lv_obj_set_style_border_width(rule, 0, 0);
    lv_obj_set_style_radius(rule, 0, 0);
    label(scr, 24, 54, &lv_font_montserrat_14, C_GREY,
          "Running from \\IC-705\\APP.BIN on FreeRTOS " tskKERNEL_VERSION_NUMBER ", LVGL 9.2.2");
    link = label(scr, 24, 72, &lv_font_montserrat_14, C_GREY, "");
    dials = label(scr, 24, 90, &lv_font_montserrat_14, C_WHITE,
                  "Dials:  MAIN +0   PBT +0   AF +0   MULTI +0");
    key = label(scr, 24, 108, &lv_font_montserrat_14, C_ACCENT, "Key:  -");
    usb = label(scr, 24, 126, &lv_font_montserrat_14, C_GREY, "");
    note = label(scr, 200, 126, &lv_font_montserrat_14, C_GREY, "");
    label(scr, 24, 150, &lv_font_montserrat_14, C_WHITE, "DSP start-up");
    for (int i = 0; i < DSP_LINES; i++)
        dsp[i] = label(scr, 30, 168 + 18 * i, &lv_font_montserrat_14, C_GREY, "");
    fm = label(scr, 24, 236, &lv_font_montserrat_28, C_GREY, "");
    radio_ui_create();
    radio_ui_show();                    /* the first frame is the radio's screen */

    {
        uint32_t t = ticks();

        lv_refr_now(0);                 /* the first frame in place, then light */
        stats.first_us = (ticks() - t) / (TICKS_PER_MS / 1000);
    }
    lcd_on((const void *)FB);
    lv_label_set_text_fmt(link, "Sub-CPU link: %u/%u frames acknowledged",
                          sublink_stats()->acked, sublink_stats()->sent);

    for (;;) {
        uint32_t t = ticks(), ms;

        show_input(key, dials);
        lv_timer_handler();
        ms = (ticks() - t) / TICKS_PER_MS;
        if (ms > stats.worst_ms)
            stats.worst_ms = ms;
        stats.frames++;
        stats.flush_ms = lv_port_flush_ms();

        if (xTaskGetTickCount() - last >= pdMS_TO_TICKS(100)) {
            struct settings bls;

            last += pdMS_TO_TICKS(100);
            settings_get(&bls);
            if (bls.bl_manual) {
                unsigned pct = bls.bl_level ? bls.bl_level : 60;
                unsigned lvl = pct * 416u / 100u;

                if (lvl < 4)
                    lvl = 4;
                if (lcd_backlight_level() != lvl)
                    lcd_backlight(lvl);
            } else {
                lcd_auto_backlight(0);
            }
            scan_poll();
            if (sublink_stats()->received != received) {
                received = sublink_stats()->received;
                lv_label_set_text_fmt(link, "Sub-CPU link: %u/%u frames acknowledged, %u received",
                                      sublink_stats()->acked, sublink_stats()->sent, received);
            }
            if (++tenths % 10 == 0) {
                uint32_t s = xTaskGetTickCount() / configTICK_RATE_HZ;
                struct settings set;

                settings_get(&set);     /* charging while on, as SET (or "charger") says */
                charger.enabled = !set.charge_off;
                charger_poll();         /* the source, the charger's limits, the CHARGE LED */

                lv_label_set_text_fmt(uptime, "Uptime:  %02u:%02u:%02u",
                                      (unsigned)(s / 3600 % 100), (unsigned)(s / 60 % 60),
                                      (unsigned)(s % 60));
            }
            if (usb_state() != shown) {
                shown = usb_state();
                lv_label_set_text_fmt(usb, "USB:  %s", usb_state_name(shown));
                lv_obj_set_style_text_color(usb, lv_color_hex(shown == USB_OPEN ? C_GREEN : C_GREY), 0);
            }
            if (dsp_status.seq != dsp_seq) {
                dsp_seq = dsp_status.seq;
                for (int i = 0; i < DSP_LINES; i++) {
                    lv_label_set_text(dsp[i], dsp_status.line[i]);
                    lv_obj_set_style_text_color(dsp[i], lv_color_hex(dsp_colours[dsp_status.state[i]]), 0);
                }
            }
            radio_sub_apply();          /* the sub-CPU's part of tuning */
            switch (ui_request) {
            case UI_REQ_MAIN:   radio_ui_show(); break;
            case UI_REQ_DEBUG:  lv_screen_load(debug_scr); break;
            case UI_REQ_DEMO:   radio_ui_demo(1); break;
            case UI_REQ_NODEMO: radio_ui_demo(0); break;
            case UI_REQ_HISTORY: radio_ui_show(); call_ui_history_open(); break;
            }
            ui_request = UI_REQ_NONE;
            if (ui_layout_state == UI_LAYOUT_WANTED) {         /* "ui reload", start-up */
                radio_ui_layout(ui_layout_text[0] ? ui_layout_text : 0, ui_layout_result,
                                sizeof ui_layout_result);
                __asm__ volatile("" ::: "memory");
                ui_layout_state = UI_LAYOUT_DONE;
            }
            if (radio_ui_shown())
                radio_ui_update();
            if (radio.hz != fm_hz || radio.volume != fm_volume) {
                fm_hz = radio.hz;
                fm_volume = radio.volume;
                lv_label_set_text_fmt(fm, "WFM  %lu.%01lu MHz    AF %d", (unsigned long)(fm_hz / 1000000),
                                      (unsigned long)(fm_hz / 100000 % 10), fm_volume);
                lv_obj_set_style_text_color(fm, lv_color_hex(C_GREEN), 0);
            }
            if ((kind = remote_note(text, sizeof text))) {
                lv_label_set_text(note, text);
                lv_obj_set_style_text_color(note, lv_color_hex(note_colours[kind]), 0);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void info(void)
{
    say("LVGL: the whole screen in %lu us; %lu rounds, the slowest %lu ms, %lu ms copying to the LCD\n",
        stats.first_us, stats.frames, stats.worst_ms, stats.flush_ms);
}

/* --------------------------------------------------------------- power */

void app_switch_off(void)
{
    gps_off_wait(6000);                 /* the GNSS receiver stopped and saved, as stock */
    bt_off_wait(2500);                  /* the BT module told and off first, as stock */
    wifi_off_wait(3000);                /* the Wi-Fi module stopped (sl_Stop), as stock */
    vTaskSuspendAll();                  /* nobody else draws or touches USB now */
    charger_switch_off();               /* the CHARGE LED off; the charger goes on as set */
    watchdog_stop();                    /* the remote task stops too; POWER may stay held */
    if (!remote_busy()) {               /* not with the card mid-write */
        settings_save();
        mem_save();
        wifi_file_poll();
    dvgw_file_poll();               /* a Wi-Fi change not yet on the card */
    }
    for (int i = 0; i < LCD_W * LCD_H; i++)
        FB[i] = 0;
    usb_stop();
    power_off();
}

/* "boot", "restart" (remote task): the Wi-Fi module stopped, left
 * powered for the next program (wifi.c, stop); a network client hears
 * what was said until then */
void app_leaving(void)
{
    wifi_leave_wait(3000);
    mem_poll();
    wifi_file_poll();
    dvgw_file_poll();
}

static void power_task(void *arg)
{
    TickType_t held = 0;

    while (power_key())                 /* still held from the press that woke us */
        vTaskDelay(pdMS_TO_TICKS(20));
    for (;;) {
        vTaskDelay(1);                  /* 1 ms: the encoders' every step */
        dials_sample();
        if (!power_key())
            held = 0;
        else if (!held)
            held = xTaskGetTickCount();
        else if (xTaskGetTickCount() - held >= pdMS_TO_TICKS(1000))
            app_switch_off();
    }
}

/* ----------------------------------------------------------------- dsp */

/* After the screen is up: the whole DSP start-up, its steps shown by the
 * gui task; then the receiver, tuned to 102.1 MHz (a station that
 * comes in on the user's radio), and from then on whatever
 * the dials and "fm" ask for. Busy-waits, so at the remote task's priority
 * (time-sliced, the watchdog keeps being fed). */
static void dsp_task(void *arg)
{
    const struct dsp_image *fpga, *prog;
    int started;

    bt_init();                          /* Bluetooth: its task, at the same time as */
    bt_start();                         /* the DSP's start (it needs nothing of it) */
    gps_init();                         /* the GNSS receiver: the same */
    wifi_init();                        /* Wi-Fi: as WIFI.TXT says, once the card is read */
    dsp_files_wait(5000, &fpga, &prog);  /* FPGA.BIN, DSPPROG.BIN if on the card */
    {
        struct settings s;              /* the card is read: GPS on or off as left */

        settings_get(&s);
        gps_set_on(!s.gps_off);
        if (s.ref_trim)                 /* the reference's calibrated trim, before */
            radio_ref_trim(s.ref_trim - 1);  /* radio_init() starts its PWM with it */

    }
    radio_tx_check = menu_ui_tx_missing;        /* who we are (SET > My Station) */
    /* Our FPGA (FPGATEST.BIN on the card) if it is there, else stock's;
     * and stock's if ours does not start: the radio always comes up */
    {
        const struct dsp_image *ours = dsp_files_ours();
        int e = -1;                     /* not started yet */

        if (ours) {
            radio_fpga_ours = 1;
            e = dsp_start(ours, prog);
            if (e != DSP_OK) {
                LOGW("our FPGA (FPGATEST.BIN) did not start: %s; stock's", dsp_error(e));
                radio_fpga_ours = 0;
            } else {
                LOGI("started on our FPGA (FPGATEST.BIN)");
            }
        }
        if (e != DSP_OK)
            e = dsp_start(fpga, prog);
        started = e == DSP_OK;
    }
    if (started) {
        struct settings s;

        /* where the radio was left (SETTINGS.BIN; the card was read
         * before dsp_files_wait returned), else the stock AF gain */
        settings_get(&s);
        radio_init();
        radio_volume(s.rx_saved ? s.af : 0x36);
        radio_bt_volume(s.bt_af);       /* the headset's (stock's 0x33 if none saved) */
        radio_mic_gain = s.multi_saved ? s.mic_gain : 50;
        radio_comp_level = s.multi_saved ? s.comp : 5;
        radio_comp_on = s.comp_on;
        radio_key.wpm = s.multi_saved ? s.key_wpm : 20;
        radio_key.pitch = s.multi_saved ? s.cw_pitch : 600;
        /* each in its range, else radio_key's default: a file saved by an
         * older program can hold keyer_saved (then its padding) and not
         * the rest [HW: ratio, rise, side tone, delay all 0] */
        if (s.keyer_saved) {
            radio_key.type = s.key_type <= 2 ? s.key_type : 0;
            radio_key.reverse = s.key_reverse & 1;
            radio_key.iambic_a = s.key_iambic_a & 1;
            if (s.key_ratio >= 28 && s.key_ratio <= 45)
                radio_key.ratio10 = s.key_ratio;
            if (s.key_rise >= 2 && s.key_rise <= 8)
                radio_key.rise_ms = s.key_rise;
            if (s.key_side <= 100 && (s.key_side || s.key_ratio))
                radio_key.side = s.key_side;    /* 0 a choice only with the rest there */
            radio_key.bkin = s.key_bkin & 1;
            if (s.key_delay >= 20 && s.key_delay <= 130)
                radio_key.delay10 = s.key_delay;
        }
        radio_tx_power = s.multi_saved ? s.rf_power : 100;  /* RF POWER as the MULTI popup shows it */
        radio_audio_out = s.audio_out <= 3 ? s.audio_out : 0;
        radio_wfm_mono = s.wfm_mono ? 1 : 0;
        tetra_mode_set_dmo_only(s.tetra_dmo ? 1 : 0);
        tetra_mode_set_follow(s.tetra_nofollow ? 0 : 1);
        if (s.rx_saved) {
            radio.rf_gain = s.rf;       /* goes out with radio_set() */
            radio_sql(s.sql);
        }
        for (int m = 0; m < 8; m++)     /* each mode's filter, as left */
            if (s.filter_hz[m]) {
                struct radio_filter f = { s.filter_hz[m], s.filter_pbt1[m], s.filter_pbt2[m],
                                          s.filter_soft[m] };

                radio_filter_put(m, &f);
            }
        radio_preamp_restore(s.band_pre);
        radio_sub_resend();             /* arm BEFORE radio_set() to avoid gui_task race on warm restart */
        radio_set(radio_ui_start_hz(), radio_ui_start_mode());
        {
            uint32_t hz = radio.hz;
            uint32_t off = (hz >= 400000000u && s.vfo_dup_uhf_hz) ? s.vfo_dup_uhf_hz
                         : (hz >= 140000000u && hz < 200000000u && s.vfo_dup_vhf_hz) ? s.vfo_dup_vhf_hz
                         : radio_default_offset(hz);
            int dup = s.vfo_dup;

            if (hz >= 144000000u && hz <= 148000000u)
                dup = (hz >= 145600000u && hz <= 145775000u) ? RADIO_DUP_MINUS : RADIO_DUP_OFF;
            radio_set_dup(dup, off, 0);
            if (radio.mode == RADIO_FM && s.fm_ctcss_mode) {
                uint16_t thz = s.fm_ctcss_hz ? s.fm_ctcss_hz : 885u;
                radio_set_ctcss((s.fm_ctcss_mode & 1) ? thz : 0, (s.fm_ctcss_mode & 2) ? thz : 0);
            }
        }
        scope_start();
        /* the span left, else stock's in WFM: +-25 kHz */
        radio_scope_span(s.scope_khz ? s.scope_khz : 50);
        radio_scope_fix(s.scope_fix);
        uint32_t boot_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
        int boot_lo_kicked = 0, boot_checked = 0;
        for (;;) {
            for (int k = 0; k < 5; k++) {      /* the paddle every 2 ms */
                vTaskDelay(pdMS_TO_TICKS(2));
                radio_key_poll();
            }
            radio_poll();
            scope_poll();
            play_poll();                /* experiment: DCR_PLAY (play_tx.c) */
            uint32_t now_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
            call_rx_poll(now_ms);

            /* Boot RX self-heal:
             * 1) At +700 ms: second STM32 LO refresh + quiet DAC1/DAC2 setup refresh
             * 2) At +2500 ms: verify live SHARC S-meter, DAC floor, and SSIF3 scope sweeps */
            if (!boot_lo_kicked && (now_ms - boot_ms) >= 700u && !radio_tx.on) {
                boot_lo_kicked = 1;
                radio_rf_refresh();
                radio_sub_resend();
            }
            if (!boot_checked && (now_ms - boot_ms) >= 2500u && !radio_tx.on) {
                int khz = radio.scope_khz ? radio.scope_khz : 50;
                boot_checked = 1;
                if (radio.smeter < 0) {
                    LOGW("boot watchdog: no SHARC S-meter, reloading DSP + LO");
                    if (dsp_reload(prog) == DSP_OK) {
                        radio_restart(radio.hz, radio.mode);
                        radio_rf_refresh();
                        radio_sub_resend();
                        scope_start();
                        radio_scope_span(khz);
                    }
                } else {
                    if (radio.smeter < 0x38) {
                        LOGW("boot watchdog: low RX floor (smeter=%x), refreshing DAC1/DAC2",
                             radio.smeter);
                        radio_rf_refresh();
                    }
                    if (scope_sweeps == 0 || scope_stats.words == 0) {
                        LOGW("boot watchdog: no scope data (span %d kHz), kicking SSIF3", khz);
                        scope_start();
                        if (khz <= 10)
                            radio_scope_span(50);
                        radio_scope_span(khz);
                    }
                }
                LOGI("boot RX check: smeter=%x sweeps=%lu words=%lu",
                     radio.smeter, (unsigned long)scope_sweeps, (unsigned long)scope_stats.words);
            }
            /* what the dials did, into the settings: saved a few seconds
             * after the last change (settings_poll) */
            settings_get(&s);
            {
                uint8_t cur_pre[29];
                int pre_chg;

                radio_preamp_snapshot(cur_pre);
                pre_chg = memcmp(cur_pre, s.band_pre, sizeof cur_pre) != 0;
                if (radio.hz && (s.hz != radio.hz || s.mode != radio.mode + 1 || s.af != radio.volume ||
                                 s.bt_af != radio.bt_volume || s.rf != radio.rf_gain || s.sql != radio.sql ||
                                 s.scope_khz != radio.scope_khz || s.scope_fix != radio.scope_fix ||
                                 pre_chg || !s.rx_saved)) {
                    radio_ui_remember(&s);      /* the station, its mode, its band key */
                    s.af = radio.volume;
                    s.bt_af = (uint8_t)radio.bt_volume;
                    s.rf = radio.rf_gain;
                    s.sql = radio.sql;
                    s.scope_khz = (uint16_t)radio.scope_khz;
                    s.scope_fix = (uint8_t)radio.scope_fix;
                    memcpy(s.band_pre, cur_pre, sizeof s.band_pre);
                    s.rx_saved = 1;
                    settings_set(&s);
                }
            }
        }
    }
    for (;;)                            /* vTaskDelete is not built in */
        vTaskDelay(portMAX_DELAY);
}

/* ---------------------------------------------------------------- main */

/* the remote task, once the card is open: what the other tasks want of it */
static void card_ready(void)
{
    dsp_files_load();                   /* first: the dsp task waits for it */
    ui_cmd_started();
    call_log_load();
    mem_load();
    wifi_file_load();
    dvgw_file_load();
}

/* the remote task's turn, as the card's owner: ID lookups, the RX HISTORY */
static void card_poll(void)
{
    ids_poll();
    call_log_poll();
    mem_poll();
    wifi_file_poll();
    dvgw_file_poll();
    meshcore_card_poll();
    ft8_card_poll();
    map_sd_poll();
}


int main(void)
{
    ticks_start();
    log_init(0);                        /* first: BOOT.BIN's log goes on */
    LOGI("%s", APP_NAME);
    power_init();
    power_led(1);
    irq_init();

    input_start();                      /* before the tasks: it reads the EEPROM */
    xTaskCreate(gui_task, "gui", 8192, 0, 2, 0);
    xTaskCreate(power_task, "power", 512, 0, 3, 0);
    xTaskCreate(dsp_task, "dsp", 1024, 0, 1, 0);
    voc_start();                        /* the vocoders' task (voc_cmd.c) */
    refcal_init();                      /* the reference's calibration (refcal.c) */
    remote_task_extend(ui_commands, ui_n_commands, card_ready);
    remote_task_poll(card_poll);
    remote_add_link(&netcon_link);      /* the command line on the network too */
    for (int i = 0; i < WEB_BROWSERS; i++)
        remote_add_link(&web_links[i]); /* and on the web page */
    web_set_input(ui_remote_input);
    scope_audio_sample = web_audio_sample;  /* the receive audio for it */
    scope_audio_right = web_audio_right;    /* and its right channel, in stereo */
    rds_start();                        /* WFM's RDS (modes/rds.c) */
    scope_rds_sample = rds_sample;
    remote_task_start(APP_NAME, info);
    vTaskStartScheduler();
    vAssertCalled(__FILE__, __LINE__);
    return 0;
}
