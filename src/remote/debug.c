/* Looking into the radio from the USB port:
 *
 *   md ADDR [COUNT] [8|16|32]   COUNT values (16) read at that width (32)
 *   mw ADDR VALUE [8|16|32]     one write at that width
 *   go ADDR                     call code sent with "load" (include/bootapi.h)
 *
 * Nothing checks the address: a register that is not there can stop the bus
 * and with it this program. */
#include "board.h"
#include "bootapi.h"
#include "mmu.h"
#include "remote.h"
#include "usb.h"

#define MD_MAX 1024                     /* values per md */

static void stop_usb(void)
{
    usb_flush(100);
    usb_stop();
}

static const struct boot_api api = {
    .magic = BOOT_API_MAGIC,
    .version = 2,
    .poll = remote_poll,
    .stop = stop_usb,
    .write = remote_send,
};

/* argument @i as a width: 8, 16 or 32; 32 if absent; 0 if wrong */
static int width(int argc, char **argv, int i)
{
    int ok;
    uint32_t w;

    if (i >= argc)
        return 32;
    w = parse_number(argv[i], 10, &ok);
    return ok && (w == 8 || w == 16 || w == 32) ? (int)w : 0;
}

int cmd_md(int argc, char **argv)
{
    int ok1, ok2 = 1, w = width(argc, argv, 2);
    uint32_t a = parse_number(argv[0], 16, &ok1);
    uint32_t count = argc > 1 ? parse_number(argv[1], 10, &ok2) : 16;

    if (!ok1 || !ok2 || !w)
        return CMD_USAGE;
    a &= ~(uint32_t)(w / 8 - 1);
    for (uint32_t i = 0; i < count && i < MD_MAX; i++, a += w / 8) {
        if (i % (128 / w) == 0)         /* 16 bytes a line */
            say(i ? "\n%08lx:" : "%08lx:", a);
        if (w == 8)
            say(" %02x", REG8(a));
        else if (w == 16)
            say(" %04x", REG16(a));
        else
            say(" %08lx", REG32(a));
    }
    say("\n");
    return CMD_OK;
}

int cmd_mw(int argc, char **argv)
{
    int ok1, ok2, w = width(argc, argv, 2);
    uint32_t a = parse_number(argv[0], 16, &ok1);
    uint32_t v = parse_number(argv[1], 16, &ok2);

    if (!ok1 || !ok2 || !w || a & (w / 8 - 1))
        return CMD_USAGE;
    if (w == 8)
        REG8(a) = v;
    else if (w == 16)
        REG16(a) = v;
    else
        REG32(a) = v;
    return CMD_OK;
}

/* ARM state; ADDR | 1 for Thumb */
int cmd_go(int argc, char **argv)
{
    int ok, r;
    uint32_t a = parse_number(argv[0], 16, &ok);

    if (!ok)
        return CMD_USAGE;
    if (!remote_may_leave("go"))
        return CMD_OK;
    say("go %08lx\n", a);
    usb_flush(100);
    cache_code_written();               /* the code "load" wrote is what runs */
    r =((int (*)(const struct boot_api *, uint32_t))a)(&api, BOOT_API_MAGIC);
    say("returned %d (%08x)\n", r, r);
    return CMD_OK;
}
