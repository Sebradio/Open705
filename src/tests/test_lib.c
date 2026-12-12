/* lib.c: vformat, crc32, memmove */
#include "host.h"
#include "lib.h"

static const char *f(const char *fmt, ...)
{
    static char out[64];
    va_list ap;

    va_start(ap, fmt);
    vformat(out, sizeof out, fmt, ap);
    va_end(ap);
    return out;
}

static void test_format(void)
{
    char small[6];

    CHECK_STR(f("plain"), "plain");
    CHECK_STR(f("%d %d %d", 0, 42, -42), "0 42 -42");
    CHECK_STR(f("%d", (int)0x80000000), "-2147483648");
    CHECK_STR(f("%u", 4294967295u), "4294967295");
    CHECK_STR(f("%x %X", 0xbeefu, 0xbeefu), "beef BEEF");
    CHECK_STR(f("%08x", 0x1234u), "00001234");
    CHECK_STR(f("%5d|%-d", 42, 7), "   42|-d");     /* no '-' flag: taken as is */
    CHECK_STR(f("%05d %5d", -42, -42), "-0042   -42");
    CHECK_STR(f("%lu %lx", (unsigned long)7, (unsigned long)255), "7 ff");
    CHECK_STR(f("%s|%6s|", "ab", "cd"), "ab|cd    |");   /* strings pad on the right */
    CHECK_STR(f("%c%c", 'o', 'k'), "ok");
    CHECK_STR(f("100%%"), "100%");
    CHECK_STR(f("%q"), "q");                            /* unknown: the letter */
    CHECK_STR(f("end %"), "end %");

    /* cut at the size, the length it would have had */
    CHECK_EQ(format(small, sizeof small, "%s", "abcdefgh"), 8);
    CHECK_STR(small, "abcde");
    CHECK_EQ(format(small, sizeof small, "%d", 12345678), 8);
    CHECK_STR(small, "12345");
}

static void test_crc(void)
{
    CHECK_EQ(crc32("123456789", 9), 0xCBF43926u);      /* zlib's check value */
    CHECK_EQ(crc32("", 0), 0);
    CHECK_EQ(crc32_more(crc32("1234", 4), "56789", 5), 0xCBF43926u);   /* in parts */
    CHECK_EQ(crc32("a", 1), 0xE8B7BE43u);
}

static void test_memmove(void)
{
    char b[] = "abcdefgh";

    memmove(b + 2, b, 4);                               /* overlapping, up */
    CHECK_STR(b, "ababcdgh");
    memmove(b, b + 2, 4);                               /* overlapping, down */
    CHECK_STR(b, "abcdcdgh");
    CHECK(memcmp("abc", "abd", 3) < 0);
    CHECK_EQ(memcmp("abc", "abc", 3), 0);
    CHECK_EQ(strlen("four"), 4);
}

int main(void)
{
    test_format();
    test_crc();
    test_memmove();
    return check_done("test_lib");
}
