/* The few C library functions the programs need, and a few helpers. memset/memcpy go byte by
 * byte: with the MMU off, Normal-memory attributes are absent and unaligned
 * word accesses fault, so no word tricks on unknown pointers. */
#include "errors.h"
#include "lib.h"

void *memset(void *d, int c, unsigned n)
{
    uint8_t *p = d;

    while (n--)
        *p++ = (uint8_t)c;
    return d;
}

void *memcpy(void *d, const void *s, unsigned n)
{
    uint8_t *p = d;
    const uint8_t *q = s;

    while (n--)
        *p++ = *q++;
    return d;
}

void *memmove(void *d, const void *s, unsigned n)
{
    uint8_t *p = d;
    const uint8_t *q = s;

    if (p < q)
        while (n--)
            *p++ = *q++;
    else
        while (n--)
            p[n] = q[n];
    return d;
}

int memcmp(const void *a, const void *b, unsigned n)
{
    const uint8_t *x = a, *y = b;

    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

unsigned strlen(const char *s)
{
    unsigned n = 0;

    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, unsigned n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b || !*a) {
            return (unsigned char)*a - (unsigned char)*b;
        }
    }
    return 0;
}

char *strcpy(char *d, const char *s)
{
    char *r = d;

    while ((*d++ = *s++))
        ;
    return r;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)s;
        if (!*s)
            return 0;
    }
}

/* printf subset: %s %c %d %u %x %X, with an optional 0 flag and width. */
int vformat(char *out, int size, const char *fmt, va_list ap)
{
    int n = 0;

#define PUT(ch) do { if (n < size - 1) out[n] = (ch); n++; } while (0)
    for (; *fmt; fmt++) {
        char digits[12];
        int width = 0, pad = ' ', len = 0, neg = 0;
        uint32_t v, base;
        const char *s;

        if (*fmt != '%') {
            PUT(*fmt);
            continue;
        }
        if (*++fmt == '0')
            pad = '0', fmt++;
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + *fmt++ - '0';
        if (*fmt == 'l')                /* long is 32 bits: as without */
            fmt++;
        switch (*fmt) {
        case 's':
            for (s = va_arg(ap, const char *); *s; s++, width--)
                PUT(*s);
            while (width-- > 0)
                PUT(' ');
            continue;
        case 'c':
            PUT((char)va_arg(ap, int));
            continue;
        case 'd':
            v = va_arg(ap, int);
            if ((int32_t)v < 0)
                neg = 1, v = -v;
            base = 10;
            break;
        case 'u':
            v = va_arg(ap, uint32_t), base = 10;
            break;
        case 'x':
        case 'X':
            v = va_arg(ap, uint32_t), base = 16;
            break;
        default:
            PUT(*fmt ? *fmt : '%');
            if (!*fmt)
                fmt--;
            continue;
        }
        do
            digits[len++] = "0123456789abcdef"[v % base] - (*fmt == 'X' && v % base > 9 ? 32 : 0);
        while (v /= base);
        if (neg && pad == '0')
            PUT('-');
        for (width -= len + neg; width > 0; width--)
            PUT(pad);
        if (neg && pad != '0')
            PUT('-');
        while (len--)                   /* not inside PUT: it may skip its argument */
            PUT(digits[len]);
    }
    out[n < size ? n : size - 1] = 0;
    return n;
#undef PUT
}

int format(char *out, int size, const char *fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vformat(out, size, fmt, ap);
    va_end(ap);
    return n;
}

uint32_t crc32(const void *data, uint32_t n)
{
    return crc32_more(0, data, n);
}

/* zlib's crc32(): @crc the CRC of what came before (0 at the start) */
uint32_t crc32_more(uint32_t crc, const void *data, uint32_t n)
{
    static const uint32_t t[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
        0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    const uint8_t *p = data;

    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ t[crc & 15];
        crc = (crc >> 4) ^ t[crc & 15];
    }
    return ~crc;
}

const char *error_name(int e)
{
    static const char *const names[] = {
        "no card", "time-out", "card error", "card busy", "card unusable",
        "no FAT16/32 file system", "FAT12", "no such file", "too big",
        "broken cluster chain", "empty file", "card full", "directory full",
        "read-back differs",
    };

    return e < 0 && -e <= (int)(sizeof names / sizeof names[0]) ? names[-e - 1] : "error";
}
