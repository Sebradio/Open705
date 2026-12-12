/* lib.c: the C library functions the programs need, and helpers. */
#ifndef LIB_H
#define LIB_H

#include <stdarg.h>
#include <stdint.h>

void *memset(void *d, int c, unsigned n);
void *memcpy(void *d, const void *s, unsigned n);
void *memmove(void *d, const void *s, unsigned n);
int memcmp(const void *a, const void *b, unsigned n);
unsigned strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, unsigned n);
char *strcpy(char *d, const char *s);
char *strchr(const char *s, int c);
/* printf subset: %s %c %d %u %x %X (%lu, %lx too), 0 flag, width */
int vformat(char *out, int size, const char *fmt, va_list ap);
int format(char *out, int size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
uint32_t crc32(const void *data, uint32_t n);   /* CRC-32 as zlib's */
uint32_t crc32_more(uint32_t crc, const void *data, uint32_t n);   /* in parts */

#endif
