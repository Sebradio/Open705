/* The remote task of FreeRTOS programs: the USB serial port and its command
 * line (src/remote) while the program runs, so that it can be updated at
 * any time:
 *
 *   python3 tools/ic705_update.py src/build/app/APP.BIN --boot
 *
 * puts the new APP.BIN on the card and starts BOOT.BIN in remote mode;
 * "run" there starts the new program. The task owns USB and the SD card,
 * and feeds the watchdog: if it has not run for WATCHDOG_SECONDS the
 * program is taken as hung and BOOT.BIN comes back (watchdog.c). It runs at
 * the lowest priority above idle: it polls every tick, and without pause
 * while a transfer is under way. */
#include "FreeRTOS.h"
#include "task.h"
#include "bt.h"
#include "gps.h"
#include "eeprom.h"
#include "charger.h"
#include "errors.h"
#include "lib.h"
#include "mmu.h"
#include "remote.h"
#include "remote_task.h"
#include "sd.h"
#include "settings.h"
#include "usb.h"
#include "watchdog.h"

static struct {
    char text[56];
    int kind;                           /* enum remote_event + 1; 0: nothing new */
} note;
static void (*app_info)(void);

int remote_note(char *text, int size)
{
    int kind;

    taskENTER_CRITICAL();
    kind = note.kind;
    if (kind) {
        for (int i = 0; i < size; i++)
            if (!(text[i] = i < size - 1 ? note.text[i] : 0))
                break;
        note.kind = 0;
    }
    taskEXIT_CRITICAL();
    return kind;
}

static void event(enum remote_event e, const char *text)
{
    taskENTER_CRITICAL();
    for (int i = 0; i < (int)sizeof note.text; i++)
        if (!(note.text[i] = i < (int)sizeof note.text - 1 ? text[i] : 0))
            break;
    note.kind = e + 1;
    taskEXIT_CRITICAL();
}

static void info(void)
{
    uint32_t secs = xTaskGetTickCount() / configTICK_RATE_HZ;

    say("FreeRTOS " tskKERNEL_VERSION_NUMBER ": %lu tasks, %u bytes of heap free, up %lu s\n",
        (uint32_t)uxTaskGetNumberOfTasks(), (unsigned)xPortGetFreeHeapSize(), secs);
    say("MMU and L1 caches %s\n", mmu_enabled() ? "on" : "off");
    settings_info();
    if (app_info)
        app_info();
}

/* "boot", "restart": the settings first, and the Bluetooth module told and
 * off (left powered, it stays silent when the next program starts it,
 * until it has been off 10 s); then the program's own (the Wi-Fi module:
 * a network client hears all said until then) */
static void leaving(void)
{
    int r = settings_save();

    gps_off_wait(6000);
    bt_off_wait(2500);
    app_leaving();
    if (r && r != E_NOCARD)
        say("settings not saved: %s\n", error_name(r));
}

/* the program again, from the card: a new APP.BIN put there over the
 * network starts without a cable (BOOT.BIN starts it at once) */
static int cmd_restart(int argc, char **argv)
{
    if (!remote_may_leave("restart"))
        return CMD_OK;
    say("restarting: APP.BIN again from the card\n");
    leaving();
    start_boot_run();                   /* back here only if it cannot */
    say("error: BOOT.BIN could not be loaded\n");
    return CMD_OK;
}

static int cmd_off(int argc, char **argv)
{
    say("switching off\n");
    remote_leave_usb();
    app_switch_off();
}

/* to try the way back to BOOT.BIN */
static int cmd_crash(int argc, char **argv)
{
    uint32_t v;

    /* strongly ordered (a register block): unaligned faults with the MMU on
     * or off; in RAM it does not once the MMU is on */
    say("reading a word at an odd register address\n");
    __asm__ volatile("ldr %0, [%1]" : "=r"(v) : "r"(0xE8201001u) : "memory");
    return CMD_OK;
}

static int cmd_hang(int argc, char **argv)
{
    say("the remote task stops; the watchdog has %u s\n", WATCHDOG_SECONDS);
    for (;;)
        __asm__ volatile("" ::: "memory");
    return CMD_OK;
}

/* the settings EEPROM, read only, at the stock firmware's addresses */
static int cmd_eeprom(int argc, char **argv)
{
    int ok1, ok2 = 1;
    uint32_t a = parse_number(argv[0], 16, &ok1);
    uint32_t n = argc > 1 ? parse_number(argv[1], 10, &ok2) : 64;
    uint8_t b[16];

    if (!ok1 || !ok2 || n > 4096 || a >= EEPROM_SIZE || n > EEPROM_SIZE - a)
        return CMD_USAGE;
    for (uint32_t i = 0; i < n; i += sizeof b) {
        int part = n - i < sizeof b ? n - i : sizeof b;

        if (eeprom_read(a + i, b, part)) {
            say("the EEPROM did not answer\n");
            return CMD_OK;
        }
        say("%05lx:", a + i);
        for (int j = 0; j < part; j++)
            say(" %02x", b[j]);
        say("\n");
    }
    return CMD_OK;
}

/* charging while on (drivers/charger.c): its state; on or off (kept in
 * the settings, as stock's SET > Function > Charging (Power ON)); regs:
 * the charger's and the detector's registers */
static int cmd_charger(int argc, char **argv)
{
    struct charger_state *c = &charger;

    if (argc && (same_text(argv[0], "on") || same_text(argv[0], "off"))) {
        struct settings s;

        settings_get(&s);
        s.charge_off = same_text(argv[0], "off");
        settings_set(&s);
        c->enabled = !s.charge_off;
    } else if (argc && same_text(argv[0], "regs")) {
        charger_dump_wanted = 1;
        for (int i = 0; i < 30 && charger_dump_wanted; i++)
            vTaskDelay(pdMS_TO_TICKS(100));
        if (charger_dump_wanted) {
            charger_dump_wanted = 0;
            say("the charger task did not answer\n");
            return CMD_OK;
        }
        for (int i = 0; i < 32; i++)
            say("%02x: %04x%s", 2 * i, charger_regs[i], i % 8 == 7 ? "\n" : "  ");
        say("detector:");
        for (int i = 0; i < 16; i++)
            say(" %02x", charger_detector_regs[i]);
        say("\n");
        return CMD_OK;
    } else if (argc) {
        return CMD_USAGE;
    }
    if (!c->ok) {
        say("the charger does not answer\n");
        return CMD_OK;
    }
    say("charging while on: %s; source: %s", c->enabled ? "on" : "off",
        c->source ? "yes" : "none");
    if (c->source)
        say(" (kind %d, VBUS %d mV, %d mA), input limit %d mA", c->type, c->vbus_mv, c->iin_ma,
            c->input_ma);
    say("\n%s, set to %d mA; battery %d mV, in %d mA, out %d mA; system %d mV (status %04x)\n",
        c->charging ? "charging" : "not charging", c->charge_ma, c->vbat_mv, c->ichg_ma,
        c->idchg_ma, c->vsys_mv, c->status);
    return CMD_OK;
}

static const struct remote_command commands[] = {
    { "off",   "", 0, "switch off",                          cmd_off },
    { "restart", "", 0, "APP.BIN again from the card (BOOT.BIN starts it at once)", cmd_restart },
    { "crash", "", 0, "test: a data abort, then BOOT.BIN",   cmd_crash },
    { "hang",  "", 0, "test: no remote task, the watchdog",  cmd_hang },
    { "eeprom", "ADDR [COUNT]", 1, "the settings EEPROM, read only", cmd_eeprom },
    { "charger", "[on|off|regs]", 0, "charging while on: its state; on or off; the chips' registers (drivers/charger.c)", cmd_charger },
};

#define MAX_COMMANDS 32
static struct remote_command all[MAX_COMMANDS];     /* these, then the program's */
static void (*app_started)(void);
static void (*app_poll)(void);

static struct remote_config config = {
    .commands = all,
    .event = event,
    .info = info,
    .leaving = leaving,
};

static void remote_task(void *arg)
{
    sd_adopt();                         /* the card as BOOT.BIN left it */
    card_open();
    settings_load();
    if (app_started)
        app_started();
    usb_init();
    remote_init(&config);
    watchdog_start();
    for (;;) {
        watchdog_feed();
        remote_poll();
        if (remote_busy()) {
            taskYIELD();
        } else {
            settings_poll();            /* a knob left alone a while: to the card */
            if (app_poll)
                app_poll();             /* the program's own work with the card */
            vTaskDelay(1);
        }
    }
}

void remote_task_extend(const struct remote_command *cmds, int n, void (*started)(void))
{
    for (int i = 0; i < n && config.n_commands < MAX_COMMANDS - (int)(sizeof commands / sizeof commands[0]); i++)
        all[config.n_commands++] = cmds[i];
    app_started = started;
}

void remote_task_poll(void (*poll)(void))
{
    app_poll = poll;
}

void remote_task_start(const char *banner, void (*more_info)(void))
{
    int own = sizeof commands / sizeof commands[0];

    /* ours first, the program's (remote_task_extend()) after them */
    memmove(all + own, all, config.n_commands * sizeof all[0]);
    memcpy(all, commands, sizeof commands);
    config.n_commands += own;
    config.banner = banner;
    app_info = more_info;
    xTaskCreate(remote_task, "remote", 2048, 0, 1, 0);
}
