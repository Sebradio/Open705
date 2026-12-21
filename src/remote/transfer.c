/* Commands with data after them, sent or received a part at a time from
 * remote_poll(), so that nothing waits:
 *
 *   put NAME SIZE CRC [DATE TIME]   SIZE bytes after "ready" to \IC-705\NAME
 *   load ADDR SIZE CRC              SIZE bytes after "ready" into RAM at ADDR
 *   shot                            "shot 480 272 RGB565 N", then N bytes
 *
 * Received data wait in the staging area (put) or go straight to RAM (load)
 * and are checked against their CRC-32 at the end; a file reaches the card
 * only if it is right, and BOOT.BIN and APP.BIN only with a valid header.
 * A put bigger than the staging area (the ID database) goes to the card a
 * piece at a time as it arrives, to clusters of its own that become the
 * file only at the end, if the CRC is right. */
#include "board.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "remote.h"

#define GIVE_UP  (5 * TICKS_PER_SEC)    /* no data for this long: the host left */
#define DEFAULT_DATE 0x5B87             /* 2025-12-07, for a put without one */
#define GR2_BASE REG32(0xFCFF770C)      /* VDC5: the frame buffer on show */
#define PIECE    0x20000u               /* a big put: 128 KB at a time (~100 ms SD pause, keeps USB alive) */

static struct {
    int active;
    int to_card;                        /* put: to the card; load: RAM only */
    uint8_t *dest;
    char name[13];
    uint32_t size, crc, got, last;
    uint16_t date, time;
    int big;                            /* bigger than the staging area */
    uint32_t fill, run;                 /* big: in STAGE now; the CRC so far */
    struct fat_stream stream;           /* big: on the card so far */
} rx;

static struct {
    const uint8_t *p;
    uint32_t left, last;
} tx;

int transfer_busy(void)
{
    return rx.active || tx.left;
}

void transfer_cancel(void)
{
    rx.active = 0;
    tx.left = 0;
}

static void receive_start(uint8_t *dest)
{
    rx.dest = dest;
    rx.got = 0;
    rx.fill = 0;
    rx.run = 0;
    rx.last = ticks();
    rx.active = 1;
    say("ready\n");
}

/* an 8.3 name of letters, digits, '_' and '-' */
static int good_name(const char *s)
{
    int base = 0, ext = -1;

    for (; *s; s++) {
        int ok = (*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') ||
                 (*s >= '0' && *s <= '9') || *s == '_' || *s == '-';

        if (*s == '.' && ext < 0) {
            ext = 0;
            continue;
        }
        if (!ok)
            return 0;
        if (ext < 0)
            base++;
        else
            ext++;
    }
    return base >= 1 && base <= 8 && ext <= 3 && ext != 0;
}

int cmd_rm(int argc, char **argv)
{
    int r;

    if (!good_name(argv[0]))
        return CMD_USAGE;
    if (!ic705_dir && card_open()) {
        say("error: card: %s\n", card_info);
        return CMD_OK;
    }
    if ((r = fat_delete(ic705_dir, argv[0])))
        say("error: %s: %s\n", argv[0], error_name(r));
    else
        say("ok %s deleted\n", argv[0]);
    return CMD_OK;
}

int cmd_put(int argc, char **argv)
{
    int ok1, ok2, ok3 = 1, ok4 = 1, i;

    rx.size = parse_number(argv[1], 10, &ok1);
    rx.crc = parse_number(argv[2], 16, &ok2);
    rx.date = DEFAULT_DATE;
    rx.time = 0;
    if (argc >= 5) {
        rx.date = parse_number(argv[3], 16, &ok3);
        rx.time = parse_number(argv[4], 16, &ok4);
    }
    if (!good_name(argv[0]) || !ok1 || !ok2 || !ok3 || !ok4)
        return CMD_USAGE;
    rx.big = rx.size > STAGE_MAX;
    if (rx.stream.first)                /* a big one cancelled part way */
        fat_stream_cancel(&rx.stream);
    if (!ic705_dir && card_open()) {
        say("error: card: %s\n", card_info);
        return CMD_OK;
    }
    for (i = 0; argv[0][i]; i++)
        rx.name[i] = argv[0][i] >= 'a' && argv[0][i] <= 'z' ? argv[0][i] - 32 : argv[0][i];
    rx.name[i] = 0;
    if (rx.big && (same_text(rx.name, "BOOT.BIN") || same_text(rx.name, "APP.BIN"))) {
        say("error: at most %lu bytes\n", STAGE_MAX);
        return CMD_OK;
    }
    rx.to_card = 1;
    remote_event(REMOTE_PROGRESS, "Receiving %s, %lu bytes", rx.name, rx.size);
    receive_start(STAGE);
    return CMD_OK;
}

/* the program running now, from its link.ld: BOOT.BIN or APP.BIN */
extern char __image_start[], __bss_end[];

/* RAM code may use: not the hook's, not BOOT.BIN's, not the program
 * running now (APP.BIN's code and heap), not the stack */
static int ram_free(uint32_t a, uint32_t n)
{
    uint32_t e = a + n;

    if (e < a || a < APP_MIN || e > RAM_STACK)
        return 0;
    if (a < (uint32_t)__bss_end && e > (uint32_t)__image_start)
        return 0;
    return e <= APP_MAX || a >= BOOT_MAX;
}

int cmd_load(int argc, char **argv)
{
    int ok1, ok2, ok3;
    uint32_t a = parse_number(argv[0], 16, &ok1);

    rx.size = parse_number(argv[1], 10, &ok2);
    rx.crc = parse_number(argv[2], 16, &ok3);
    if (!ok1 || !ok2 || !ok3 || !rx.size)
        return CMD_USAGE;
    if (!remote_may_leave("load"))     /* what it loads is meant for "go" */
        return CMD_OK;
    if (!ram_free(a, rx.size)) {
        say("error: %08lx..%08lx is not free RAM (%08lx..%08lx, %08lx..%08lx,"
            " not this program's %08lx..%08lx)\n", a, a + rx.size - 1,
            APP_MIN, APP_MAX - 1, BOOT_MAX, RAM_STACK - 1,
            (uint32_t)__image_start, (uint32_t)__bss_end - 1);
        return CMD_OK;
    }
    rx.name[0] = 0;
    rx.to_card = 0;
    rx.big = 0;
    receive_start((uint8_t *)a);
    return CMD_OK;
}

/* all of it has arrived */
static void receive_done(void)
{
    uint32_t crc = rx.big ? rx.run : crc32(rx.dest, rx.size);
    const char *why = 0;
    int r;

    rx.active = 0;
    if (rx.big) {
        if (crc != rx.crc) {
            fat_stream_cancel(&rx.stream);
            fail("%s CRC %08lx, expected %08lx", rx.name, crc, rx.crc);
        } else if ((r = fat_stream_end(&rx.stream, ic705_dir, rx.name, rx.date, rx.time))) {
            fail("writing %s: %s", rx.name, error_name(r));
        } else {
            say("ok %s %lu bytes written\n", rx.name, rx.size);
            remote_event(REMOTE_DONE, "%s updated, %lu bytes", rx.name, rx.size);
        }
        return;
    }
    if (crc != rx.crc) {
        fail("%s CRC %08lx, expected %08lx", rx.to_card ? rx.name : "data", crc, rx.crc);
        return;
    }
    if (!rx.to_card) {
        say("ok %lu bytes at %08lx\n", rx.size, (uint32_t)rx.dest);
        return;
    }
    if (same_text(rx.name, "BOOT.BIN"))
        why = check_header(STAGE, rx.size, BOOT_MAX);
    else if (same_text(rx.name, "APP.BIN"))
        why = check_header(STAGE, rx.size, APP_MAX);
    if (why) {
        fail("%s: %s; not written", rx.name, why);
        return;
    }
    if ((r = fat_write(ic705_dir, rx.name, STAGE, rx.size, rx.date, rx.time))) {
        fail("writing %s: %s", rx.name, error_name(r));
        return;
    }
    say("ok %s %lu bytes written\n", rx.name, rx.size);
    remote_event(REMOTE_DONE, "%s updated, %lu bytes", rx.name, rx.size);
}

/* big: STAGE full, or the end: to the card */
static int piece_out(void)
{
    int r;

    rx.run = crc32_more(rx.run, STAGE, rx.fill);
    if ((r = fat_stream_add(&rx.stream, STAGE, rx.fill))) {
        rx.active = 0;
        fail("writing %s: %s", rx.name, error_name(r));
        return r;
    }
    rx.fill = 0;
    rx.last = ticks();                  /* writing is not the host's silence */
    return 0;
}

static void receive(void)
{
    uint32_t want = rx.size - rx.got;
    int k;

    if (rx.big && want > PIECE - rx.fill)
        want = PIECE - rx.fill;
    k = remote_read(rx.big ? STAGE + rx.fill : rx.dest + rx.got, want);
    if (k) {
        rx.got += k;
        rx.fill += k;
        rx.last = ticks();
        if (rx.big && (rx.fill == PIECE || rx.got >= rx.size) && piece_out()) {
            say(PROMPT);
            return;
        }
    } else if (ticks() - rx.last > GIVE_UP || !remote_open()) {
        rx.active = 0;
        if (rx.big)
            fat_stream_cancel(&rx.stream);
        fail("%lu of %lu bytes, then nothing", rx.got, rx.size);
        say(PROMPT);
        return;
    }
    if (rx.got >= rx.size) {
        receive_done();
        say(PROMPT);
    }
}

/* what the LCD shows, whoever drew it: little-endian RGB565, row by row
 * from the top left */
int cmd_shot(int argc, char **argv)
{
    uint32_t fb = GR2_BASE;

    if (!fb) {
        say("error: the LCD is off\n");
        return CMD_OK;
    }
    tx.p = (const uint8_t *)fb;
    tx.left = LCD_W * LCD_H * 2;
    tx.last = ticks();
    say("shot %u %u RGB565 %lu\n", LCD_W, LCD_H, tx.left);
    return CMD_OK;
}

/* \IC-705\NAME into STAGE and streamed back over the link:
 *   "get NAME SIZE CRC\n", then SIZE raw bytes */
int cmd_get(int argc, char **argv)
{
    uint32_t cluster, size, sum;
    char name[13];
    int r, i;

    if (!good_name(argv[0]))
        return CMD_USAGE;
    if (!ic705_dir && card_open()) {
        say("error: card: %s\n", card_info);
        return CMD_OK;
    }
    for (i = 0; argv[0][i]; i++)
        name[i] = argv[0][i] >= 'a' && argv[0][i] <= 'z' ? argv[0][i] - 32 : argv[0][i];
    name[i] = 0;
    if ((r = fat_find_in(ic705_dir, name, 0, &cluster, &size))) {
        say("error: %s: %s\n", name, error_name(r));
        return CMD_OK;
    }
    if (size > STAGE_MAX) {
        say("error: %s: too big (%lu > %lu)\n", name, size, (unsigned long)STAGE_MAX);
        return CMD_OK;
    }
    if (size && (r = fat_load(cluster, size, STAGE, STAGE_MAX))) {
        say("error: %s: %s\n", name, error_name(r));
        return CMD_OK;
    }
    sum = crc32(STAGE, size);
    tx.p = STAGE;
    tx.left = size;
    tx.last = ticks();
    say("get %s %lu %08lx\n", name, size, sum);
    return CMD_OK;
}

static void send(void)
{
    int k = remote_send(tx.p, tx.left > 4096 ? 4096 : tx.left);

    if (k) {
        tx.p += k;
        tx.left -= k;
        tx.last = ticks();
    } else if (!remote_open() || ticks() - tx.last > GIVE_UP) {
        tx.left = 0;
    }
    if (!tx.left)
        say(PROMPT);
}

void transfer_poll(void)
{
    if (rx.active)
        receive();
    else if (tx.left)
        send();
}
