/* The command line on the USB port. A terminal program (or
 * tools/ic705_update.py) opens the port and gets the banner and "ic705> ";
 * a line ends with CR or LF; Ctrl-U discards what was typed, backspace
 * deletes. Output only goes out while the port is open.
 *
 * The commands are two tables: the common ones below, then the program's
 * own (struct remote_config). A command is a function
 * int cmd_x(int argc, char **argv) and a line in a table; "help" lists
 * them, and a command given too few arguments, or returning CMD_USAGE, gets
 * its usage shown. */
#include <stdarg.h>
#include "board.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "remote.h"
#include "usb.h"

#define MAX_ARGS   6
#define HELP_WIDTH 30                   /* "name args" column in help */

static int cmd_help(int argc, char **argv);
static int cmd_info(int argc, char **argv);
static int cmd_echo(int argc, char **argv);
static int cmd_ls(int argc, char **argv);
static int cmd_boot(int argc, char **argv);
static int cmd_log(int argc, char **argv);

static const struct remote_command common[] = {
    { "help", "",                          0, "this list",                         cmd_help },
    { "info", "",                          0, "version, USB, the card",            cmd_info },
    { "echo", "TEXT",                      0, "print TEXT",                        cmd_echo },
    { "ls",   "",                          0, "the files in \\IC-705",             cmd_ls },
    { "put",  "NAME SIZE CRC [DATE TIME]", 3, "a file to \\IC-705: SIZE bytes after \"ready\"", cmd_put },
    { "boot", "",                          0, "start BOOT.BIN, in remote mode",    cmd_boot },
    { "shot", "",                          0, "the screen: \"shot 480 272 RGB565 N\", N bytes", cmd_shot },
    { "load", "ADDR SIZE CRC",             3, "into RAM: SIZE bytes after \"ready\"", cmd_load },
    { "go",   "ADDR",                      1, "call the code at ADDR",             cmd_go },
    { "md",   "ADDR [COUNT] [8|16|32]",    1, "show memory or registers",          cmd_md },
    { "mw",   "ADDR VALUE [8|16|32]",      2, "write memory or a register",        cmd_mw },
    { "dsp",  "pins|fpga|boot|ver|st|up|id|rd A|fl N B..|bb N B..|w W..|img [OFF [N]]|tr", 1, "the main DSP by hand (remote/dsp_cmd.c)", cmd_dsp },
    { "fm",   "[MHZ] [VOL|MODE]|status on|off|sql N", 0, "receive: tune, mode (lsb usb cw rtty am fm wfm dmr), AF gain; the DSP's status words (drivers/radio.c)", cmd_fm },
    { "tx",   "on [S]|off|power PCT|drive HEX|ref HEX|bias F D|cal|level HEX|sub REG HEX|subcmd HEX|flash|st", 0, "transmit S seconds (2, at most 30) where it receives; the drive DAC; the reference trim; stock's SHARC from the flash (drivers/radio.c)", cmd_tx },
    { "bt",   "on|off|st|link on|off|out auto|spk|bt|both|send HEX..",        1, "the Bluetooth module: on (again: reconnects), off, its state, a frame FE F1 HEX.. FD (drivers/bt.c)", cmd_bt },
    { "gps",  "[on|off|raw on|off|send CMD..|cold]", 0, "the GNSS receiver: its state; on or off; its NMEA to the log; \"@CMD\" to it; a cold start (drivers/gps.c)", cmd_gps },
    { "scope", "[raw N]|cap|ssif 3|5|dv N|play on|off|st|lag",   0, "the band scope's data from the SHARC (drivers/scope_rx.c); dv N: the DSP's probe (its 7C word, src/dsp/main.c)", cmd_scope },
    { "log",  "[all|on|off|level E|W|I|D]", 0, "the log since the last \"log\" (all: what is kept; on/off: as it comes)", cmd_log },
};
#define N_COMMON (int)(sizeof common / sizeof common[0])

static const struct remote_config *cfg;
static char line[96];
static int line_len;
/* new log lines go out as they are written (log on), from where @followed
 * says; on at the start of every session. Tools turn it off: a line coming
 * between a command and its answer would be taken for part of it. */
static int follow;
static uint32_t followed;
static enum log_level level = LOG_INFO;     /* "log level": what is shown, this and above */

void remote_init(const struct remote_config *config)
{
    cfg = config;
}

int remote_busy(void)
{
    return transfer_busy();
}

int remote_send(const void *p, int n)
{
    return usb_state() == USB_OPEN ? usb_write(p, n) : 0;
}

/* printf to the port; "\n" goes out as "\r\n" */
void say(const char *fmt, ...)
{
    char s[160], out[320];
    va_list ap;
    int n, k = 0;
    uint32_t t = ticks();

    va_start(ap, fmt);
    n = vformat(s, sizeof s, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof s - 1)
        n = sizeof s - 1;
    for (int i = 0; i < n; i++) {
        if (s[i] == '\n')
            out[k++] = '\r';
        out[k++] = s[i];
    }
    for (int done = 0; done < k && usb_state() == USB_OPEN; ) {
        int w = usb_write(out + done, k - done);

        done += w;
        if (w)
            t = ticks();
        else if (ticks() - t > TICKS_PER_SEC / 2)
            break;                      /* the host stopped reading */
        if (done < k)
            usb_poll();
    }
}

void remote_event(enum remote_event e, const char *fmt, ...)
{
    char s[80];
    va_list ap;

    if (!cfg || !cfg->event)
        return;
    va_start(ap, fmt);
    vformat(s, sizeof s, fmt, ap);
    va_end(ap);
    cfg->event(e, s);
}

void fail(const char *fmt, ...)
{
    char s[80];
    va_list ap;

    va_start(ap, fmt);
    vformat(s, sizeof s, fmt, ap);
    va_end(ap);
    say("error: %s\n", s);
    remote_event(REMOTE_ERROR, "%s", s);
}

uint32_t parse_number(const char *s, int base, int *ok)
{
    uint32_t v = 0;
    int n = 0;

    for (; *s; s++, n++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 :
                *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : 99;

        if (d >= base || n >= (base == 16 ? 8 : 9)) {
            *ok = 0;
            return 0;
        }
        v = v * base + d;
    }
    *ok = n > 0;
    return v;
}

int same_text(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if ((*a | 0x20) != (*b | 0x20))
            return 0;
    return *a == *b;
}

/* the command called @name in either table, or 0 */
static const struct remote_command *find(const char *name)
{
    for (int i = 0; i < N_COMMON; i++)
        if (same_text(name, common[i].name))
            return &common[i];
    for (int i = 0; cfg && i < cfg->n_commands; i++)
        if (same_text(name, cfg->commands[i].name))
            return &cfg->commands[i];
    return 0;
}

/* ------------------------------------------------- the common commands */

static void help_line(const struct remote_command *c)
{
    char s[64];
    int n = format(s, sizeof s, "%s%s%s", c->name, c->args[0] ? " " : "", c->args);

    if (n > (int)sizeof s - 1)          /* format() counts what did not fit */
        n = sizeof s - 1;               /* ("ui"'s arguments): s[n] was past s */
    while (n < HELP_WIDTH && n < (int)sizeof s - 1)
        s[n++] = ' ';
    s[n] = 0;
    say("%s ", s);                      /* apart: say() keeps 159 characters, */
    say("%s\n", c->what);               /* and a long line lost its newline */
}

static int cmd_help(int argc, char **argv)
{
    for (int i = 0; i < N_COMMON; i++)
        help_line(&common[i]);
    for (int i = 0; cfg && i < cfg->n_commands; i++)
        help_line(&cfg->commands[i]);
    return CMD_OK;
}

static int cmd_info(int argc, char **argv)
{
    const struct usb_stats *st = usb_stats();

    say("%s\n", cfg ? cfg->banner : "IC-705");
    say("USB address %u, %lu requests, %lu bus resets, %lu bytes in, %lu out\n",
        st->address, st->setups, st->resets, st->rx, st->tx);
    say("card: %s\n", card_info);
    if (cfg && cfg->info)
        cfg->info();
    return CMD_OK;
}

static int cmd_echo(int argc, char **argv)
{
    for (int i = 0; i < argc; i++)
        say(i ? " %s" : "%s", argv[i]);
    say("\n");
    return CMD_OK;
}

static void list_entry(const char *name, uint32_t size, int is_dir, void *ctx)
{
    if (name[0] == '.')
        return;
    if (is_dir)
        say("  %12s  <dir>\n", name);
    else
        say("  %12s  %lu\n", name, size);
}

static int cmd_ls(int argc, char **argv)
{
    if (!ic705_dir && card_open())
        say("error: card: %s\n", card_info);
    else
        fat_dir(ic705_dir, list_entry, 0);
    return CMD_OK;
}

static int cmd_boot(int argc, char **argv)
{
    if (cfg && cfg->leaving)
        cfg->leaving();
    start_boot(0);                      /* back here only if it cannot */
    return CMD_OK;
}

/* a log line, if its level is shown; 1 if it was */
static int show_line(const char *s)
{
    if (log_line_level(s) > level)
        return 0;
    say("%s", s);
    return 1;
}

static int cmd_log(int argc, char **argv)
{
    static uint32_t shown;              /* where the last "log" stopped */
    static const char letters[] = "ewid";
    char s[256];

    if (argc && (same_text(argv[0], "on") || same_text(argv[0], "off"))) {
        follow = same_text(argv[0], "on");
        followed = log_head();
        return CMD_OK;
    }
    if (argc == 2 && same_text(argv[0], "level")) {
        for (int i = 0; letters[i]; i++)
            if (argv[1][0] == letters[i] || argv[1][0] == letters[i] - 32) {
                level = i;
                return CMD_OK;
            }
        return CMD_USAGE;
    }
    if (argc && same_text(argv[0], "all"))
        shown = log_oldest();
    else if (argc)
        return CMD_USAGE;
    while (log_read_line(&shown, s, sizeof s) > 0)
        show_line(s);
    return CMD_OK;
}

/* ---------------------------------------------------------- a line */

/* the words of @s, at spaces, into @argv; returns how many */
static int split(char *s, char **argv, int max)
{
    int n = 0;

    for (;;) {
        while (*s == ' ')
            *s++ = 0;
        if (!*s || n == max)
            return n;
        argv[n++] = s;
        while (*s && *s != ' ')
            s++;
    }
}

static unsigned lines_run;

/* command lines run so far (BOOT.BIN: did the computer ask for anything?) */
unsigned remote_lines(void)
{
    return lines_run;
}

static void run_line(char *s)
{
    char *argv[MAX_ARGS + 1];
    int argc = split(s, argv, MAX_ARGS + 1);
    const struct remote_command *c;

    if (!argc)
        return;
    lines_run++;
    if (!(c = find(argv[0]))) {
        say("unknown command: %s (try help)\n", argv[0]);
        return;
    }
    if (argc - 1 < c->min_args || c->run(argc - 1, argv + 1) == CMD_USAGE)
        say("usage: %s%s%s\n", c->name, c->args[0] ? " " : "", c->args);
}

/* ---------------------------------------------------------- the port */

/* log on: lines written since the last look, then the prompt and what was
 * being typed, again */
static void follow_log(void)
{
    char s[256];
    int any = 0;

    if (!follow || usb_state() != USB_OPEN)
        return;
    while (log_read_line(&followed, s, sizeof s) > 0) {
        if (log_line_level(s) > level)
            continue;
        if (!any)
            say("\r");
        any = show_line(s);
    }
    if (any) {
        say(PROMPT);
        remote_send(line, line_len);
    }
}

void remote_poll(void)
{
    static enum usb_state last;
    enum usb_state s;
    uint8_t in[64];
    int n;

    log_tick();                         /* the log's clock wraps every 12 minutes */
    usb_poll();
    s = usb_state();
    if (s != last && cfg && cfg->usb_changed)
        cfg->usb_changed();
    if (s == USB_OPEN && last != USB_OPEN) {       /* a new session */
        line_len = 0;
        transfer_cancel();
        follow = 1;
        followed = log_oldest();        /* the log kept so far first */
        say("\n%s\n" PROMPT, cfg ? cfg->banner : "IC-705");
    }
    last = s;

    if (transfer_busy()) {
        transfer_poll();
        return;
    }
    n = usb_read(in, sizeof in);
    for (int i = 0; i < n; i++) {
        char ch = in[i];

        if (ch == '\r' || ch == '\n') {
            if (ch == '\n' && line_len == 0)
                continue;               /* the LF of a CR LF */
            say("\n");
            line[line_len] = 0;
            line_len = 0;
            run_line(line);
            if (transfer_busy())
                return;                 /* its data come next */
            say(PROMPT);
        } else if (ch == 21) {          /* Ctrl-U */
            line_len = 0;
        } else if (ch == 8 || ch == 127) {
            if (line_len) {
                line_len--;
                say("\b \b");
            }
        } else if (ch >= 32 && ch < 127 && line_len < (int)sizeof line - 1) {
            line[line_len++] = ch;
            remote_send(&ch, 1);
        }
    }
    follow_log();
}
