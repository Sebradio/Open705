/* The log (log.h): lines in a ring of LOG_SIZE bytes in RAM at RAM_LOG,
 * the oldest overwritten. The ring and its header live outside every
 * program's own memory, so BOOT.BIN and APP.BIN share them and a restart
 * keeps them. Interrupts are off while a line goes in, so any task and any
 * interrupt may write. */
#include <stdarg.h>
#include "board.h"
#include "lib.h"
#include "log.h"

#define LOG_MAGIC 0x31474F4Cu           /* "LOG1" */

struct log {
    uint32_t magic, check;              /* check: ~magic ^ base_lo, a sound header */
    uint32_t head;                      /* bytes ever written */
    uint32_t base_lo, base_hi;          /* the clock when the log began */
    uint32_t hi, last;                  /* the clock's wraps, its last count */
};

#define LOG ((struct log *)RAM_LOG)
#define RING ((char *)(RAM_LOG + 64))

static uint32_t irq_save(void)
{
    uint32_t cpsr;

    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    return cpsr;
}

static void irq_restore(uint32_t cpsr)
{
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

/* the clock, 64 bits: the count with the wraps above it (interrupts off) */
static uint64_t now(void)
{
    uint32_t t = ticks();

    if (t < LOG->last)
        LOG->hi++;
    LOG->last = t;
    return (uint64_t)LOG->hi << 32 | t;
}

void log_init(int fresh)
{
    uint32_t cpsr = irq_save();

    if (fresh || LOG->magic != LOG_MAGIC || LOG->check != (~LOG_MAGIC ^ LOG->base_lo)) {
        uint64_t t;

        LOG->hi = 0;
        LOG->last = ticks();
        t = now();
        LOG->head = 0;
        LOG->base_lo = (uint32_t)t;
        LOG->base_hi = (uint32_t)(t >> 32);
        LOG->magic = LOG_MAGIC;
        LOG->check = ~LOG_MAGIC ^ LOG->base_lo;
    }
    irq_restore(cpsr);
}

void log_tick(void)
{
    uint32_t cpsr = irq_save();

    (void)now();
    irq_restore(cpsr);
}

void log_write(enum log_level level, const char *tag, const char *fmt, ...)
{
    static const char letter[] = "EWID";
    char s[448];                        /* 128 bytes in hex, with room */
    va_list ap;
    uint32_t cpsr, ms;
    int n;

    if (LOG->magic != LOG_MAGIC)        /* log_init() not called yet */
        log_init(1);
    cpsr = irq_save();
    ms = (uint32_t)((now() - ((uint64_t)LOG->base_hi << 32 | LOG->base_lo)) / TICKS_PER_MS);
    irq_restore(cpsr);

    n = format(s, sizeof s - 1, "%5u.%03u %c %6s ", (unsigned)(ms / 1000), (unsigned)(ms % 1000),
               letter[level & 3], tag);
    va_start(ap, fmt);
    n += vformat(s + n, sizeof s - 1 - n, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof s - 2)
        n = sizeof s - 2;
    while (n && s[n - 1] == '\n')       /* the log ends the line itself */
        n--;
    s[n++] = '\n';

    cpsr = irq_save();
    for (int i = 0; i < n; i++)
        RING[LOG->head++ % LOG_SIZE] = s[i];
    irq_restore(cpsr);
}

/* the first whole line kept (interrupts off) */
static uint32_t oldest(void)
{
    uint32_t at;

    if (LOG->head <= LOG_SIZE)
        return 0;
    at = LOG->head - LOG_SIZE;          /* likely in the middle of a line */
    while (at != LOG->head && RING[at % LOG_SIZE] != '\n')
        at++;
    return at == LOG->head ? at : at + 1;
}

uint32_t log_oldest(void)
{
    uint32_t cpsr = irq_save(), at = oldest();

    irq_restore(cpsr);
    return at;
}

int log_read_line(uint32_t *from, char *out, int max)
{
    uint32_t cpsr = irq_save();
    int n = 0;

    if (LOG->head - *from > LOG_SIZE)   /* overwritten meanwhile */
        *from = oldest();
    while (*from != LOG->head) {
        char ch = RING[(*from)++ % LOG_SIZE];

        if (n < max - 1)
            out[n++] = ch;
        if (ch == '\n')
            break;
    }
    irq_restore(cpsr);
    out[n] = 0;
    return n;
}

uint32_t log_head(void)
{
    return LOG->head;
}

enum log_level log_line_level(const char *line)
{
    /* "%5u.%03u %c": the letter after the time */
    const char *p = line;

    while (*p == ' ')
        p++;
    while (*p && *p != ' ')
        p++;
    switch (p[0] ? p[1] : 0) {
    case 'E': return LOG_ERROR;
    case 'W': return LOG_WARN;
    case 'D': return LOG_DEBUG;
    default:  return LOG_INFO;
    }
}
