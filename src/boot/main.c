/* BOOT.BIN, the card's boot stage. hook loads it from
 * \IC-705\BOOT.BIN to 0x20700000 when the radio is switched on with POWER.
 *
 * It decides who gets the radio:
 *
 *   - no USB cable: APP.BIN, at once;
 *   - a cable: it waits for the computer. If the host has set the port up
 *     within WAIT_CONFIGURED and a program (tools/ic705_update.py, a
 *     terminal) opens it within WAIT_OPEN after that, remote mode;
 *     otherwise APP.BIN. In remote mode so, APP.BIN all the same when no
 *     command comes within AUTO_RUN: a program left running on the
 *     computer (the console hub) opens the port too, wanting nothing;
 *   - started again by "boot", or by APP.BIN that stopped (REMOTE_STAY):
 *     remote mode, at once, with why it stopped on the screen;
 *   - started again by APP.BIN's "restart" (REMOTE_RUN_MAGIC): APP.BIN
 *     again, at once, whatever the cable;
 *   - APP.BIN missing or damaged: remote mode, with why on the screen.
 *
 * APP.BIN gets the radio to itself, always in the same state: USB stopped,
 * the LCD and the POWER LED off, interrupts off, the MMU and the caches
 * off, the SD card set up, the cycle counter running. It does not come
 * back.
 *
 * Remote mode shows a status screen (screen.c) and serves the command line
 * on the USB port (src/remote) until "run" hands the radio to APP.BIN,
 * "boot" starts BOOT.BIN again, or POWER held for 1 s switches off. */
#define LOG_TAG "boot"
#include "boot.h"
#include "fat.h"
#include "lcd.h"
#include "log.h"
#include "power.h"
#include "remote.h"
#include "sd.h"
#include "usb.h"

#define WAIT_CONFIGURED (5 * TICKS_PER_SEC)
#define WAIT_OPEN       (2 * TICKS_PER_SEC)
#define CABLE_SETTLE    (10 * TICKS_PER_MS)
#define AUTO_RUN        (500 * TICKS_PER_MS)  /* ic705_update.py sends at once */

static struct {                         /* ms from power-on, 0: not yet */
    uint32_t configured, opened;
} host_times;
static uint32_t power_on;               /* ticks() at the start */

static uint32_t ms_since_power_on(void)
{
    return (ticks() - power_on) / TICKS_PER_MS;
}

/* new code in memory: nothing of the old may be in the I-cache or the
 * branch predictor */
static void forget_old_code(void)
{
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0\n\t"
                     "mcr p15, 0, %0, c7, c5, 6\n\t"
                     "dsb\n\tisb" :: "r"(0) : "memory");
}

/* APP.BIN, loaded and checked where it goes; returns only if it cannot */
static void start_app(void)
{
    const struct header *h;
    uint32_t size, cluster, load;

    if (!ic705_dir && card_open()) {
        fail("card: %s", card_info);
        return;
    }
    if (fat_find_in(ic705_dir, "APP.BIN", 0, &cluster, &size)) {
        fail("no APP.BIN");
        return;
    }
    if (size < 516 || fat_load(cluster, 512, STAGE, 512)) {
        fail("APP.BIN unreadable");
        return;
    }
    load = ((const struct header *)STAGE)->load;
    if (load < APP_MIN + 512 || load >= APP_MAX) {
        fail("APP.BIN loads at %08lx, outside %08lx..%08lx", load, APP_MIN + 512, APP_MAX - 1);
        return;
    }
    if (!(h = load_file("APP.BIN", (uint8_t *)(load - 512), APP_MAX - (load - 512), APP_MAX)))
        return;
    say("starting APP.BIN, %lu bytes at %08lx\n", h->size, h->load);
    remote_leave_usb();
    screen_off();                       /* the hand-over state, whatever came before */
    power_led(0);
    __asm__ volatile("cpsid if");
    forget_old_code();
    ((void (*)(void))h->entry)();
    for (;;)                            /* it should not return */
        __asm__ volatile("wfi");
}

static void __attribute__((noreturn)) switch_off(void)
{
    screen_message("Switching off");
    remote_leave_usb();
    power_off();
}

/* ----------------------------------------------------- remote mode */

static int cmd_run(int argc, char **argv)
{
    start_app();                        /* back here only if it cannot */
    return CMD_OK;
}

static int cmd_off(int argc, char **argv)
{
    say("switching off\n");
    switch_off();
}

static const struct remote_command commands[] = {
    { "run", "", 0, "hand the radio over to APP.BIN", cmd_run },
    { "off", "", 0, "switch off",                     cmd_off },
};

static void event(enum remote_event e, const char *text)
{
    screen_note(e == REMOTE_ERROR ? C_RED : e == REMOTE_DONE ? C_GREEN : C_ACCENT, "%s", text);
}

static char app_stopped[REMOTE_WHY_SIZE];  /* why APP.BIN came back, "": it did not */

static void info(void)
{
    if (app_stopped[0])
        say("APP.BIN stopped: %s\n", app_stopped);
    if (host_times.opened)              /* remote mode from the wait at power-on */
        say("host: configured %lu ms, port opened %lu ms after power-on\n",
            host_times.configured, host_times.opened);
}

static const struct remote_config remote = {
    .banner = "IC-705 SD boot " VERSION,
    .commands = commands,
    .n_commands = sizeof commands / sizeof commands[0],
    .event = event,
    .usb_changed = screen_status,
    .info = info,
};

/* With a cable in: does a computer want remote mode? */
static int computer_waiting(void)
{
    uint32_t start = ticks(), configured = 0;

    for (;;) {
        uint32_t now = ticks();

        remote_poll();
        if (now - start > WAIT_CONFIGURED + WAIT_OPEN)
            return 0;                   /* in any case */
        switch (usb_state()) {
        case USB_NO_CABLE:
            return 0;
        case USB_OPEN:
            host_times.opened = ms_since_power_on();
            return 1;
        case USB_CONFIGURED:
            if (!configured) {
                configured = now;
                host_times.configured = ms_since_power_on();
            }
            if (now - configured > WAIT_OPEN)
                return 0;
            break;
        default:
            if (!configured && now - start > WAIT_CONFIGURED)
                return 0;
            break;
        }
    }
}

/* the status screen and the command line, until a command or POWER ends it;
 * @auto_run: APP.BIN after AUTO_RUN if no command came by then */
static void __attribute__((noreturn)) remote_mode(int auto_run)
{
    uint32_t mark = ticks(), held_since = 0, tenths = 0, entered = ticks();
    int held = power_key() ? 2 : 0;     /* 2: the switch-on press, until let go */

    power_led(1);
    screen_on();
    for (;;) {
        uint32_t now = ticks();

        remote_poll();
        if (auto_run && (remote_lines() || remote_busy())) {
            auto_run = 0;                   /* the computer wants us: stay */
        } else if (auto_run && now - entered >= AUTO_RUN) {
            LOGI("no command from the computer: APP.BIN");
            usb_stop();
            start_app();                    /* returns only if it cannot */
            usb_init();
            auto_run = 0;
        }
        if (now - mark >= TICKS_PER_SEC / 10) {
            mark += TICKS_PER_SEC / 10;
            lcd_auto_backlight(0);
            if (++tenths % 10 == 0)
                screen_status();
        }
        if (!power_key()) {
            held = 0;
        } else if (!held) {
            held = 1;
            held_since = now;
        } else if (held == 1 && now - held_since >= TICKS_PER_SEC) {
            switch_off();
        }
    }
}

int main(void)
{
    int stay = REMOTE_STAY == REMOTE_STAY_MAGIC;
    int run = REMOTE_STAY == REMOTE_RUN_MAGIC;

    if (stay)                           /* from APP.BIN's watchdog or a fault */
        for (int i = 0; i < REMOTE_WHY_SIZE - 1 && REMOTE_WHY[i]; i++) {
            if (REMOTE_WHY[i] < ' ' || REMOTE_WHY[i] > '~') {
                app_stopped[0] = 0;     /* not text: an older program's "boot" */
                break;
            }
            app_stopped[i] = REMOTE_WHY[i];
        }
    REMOTE_STAY = 0;
    ticks_start();
    /* the log first: a new one after power-on; after a restart ("boot", a
     * crash, the watchdog) the old one goes on, with what led to it */
    log_init(!stay && !run);
    LOGI("BOOT.BIN %s", stay ? "started again" : run ? "started again, for APP.BIN" :
         "after power-on");
    power_on = ticks();
    power_init();
    usb_init();
    remote_init(&remote);
    sd_adopt();                         /* SDHI0 as the hook left it */
    card_open();

    for (uint32_t t = ticks(); ticks() - t < CABLE_SETTLE;)
        usb_poll();                     /* the cable, its VBUS input settled */
    int auto_run = 0;

    if (run) {
        /* the LCD is still on from APP.BIN: on here too, so that
         * start_app() leaves it off, as the hand-over wants */
        screen_on();
        screen_note(C_GREEN, "Restarting APP.BIN");
        usb_stop();
        start_app();                    /* returns only if it cannot */
        usb_init();
    } else if (stay && app_stopped[0]) {
        screen_note(C_RED, "APP.BIN stopped: %s", app_stopped);
    } else if (stay) {
        screen_note(C_GREEN, "Remote mode: BOOT.BIN started again");
    } else if (usb_state() != USB_NO_CABLE && computer_waiting()) {
        screen_note(C_GREEN, "Remote mode: \"run\" starts APP.BIN");
        auto_run = 1;
    } else {
        usb_stop();
        start_app();                    /* returns only if it cannot */
        usb_init();
    }
    remote_mode(auto_run);
}
