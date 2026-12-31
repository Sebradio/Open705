#ifndef FT8_COMPAT_H
#define FT8_COMPAT_H

#ifdef FT8_HOST_TEST
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define PI_F 3.14159265358979323846f
#define format snprintf
#else

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#define _STDIO_H_
#define _STDLIB_H_
#define _STRING_H_
#define _CTYPE_H_
#define _MATH_H_
#include "lib.h"
#include "dsp_math.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M_PI 3.14159265358979323846
#define PI_F 3.14159265358979323846f

static inline float ft8_wrap_pi(float x)
{
    if (x > PI_F || x < -PI_F) {
        int k = (int)(x * (1.0f / (2.0f * PI_F)));
        x -= (float)k * (2.0f * PI_F);
        while (x > PI_F) x -= 2.0f * PI_F;
        while (x < -PI_F) x += 2.0f * PI_F;
    }
    return x;
}

static inline float sinf(float x) { return sin_(ft8_wrap_pi(x)); }
static inline float cosf(float x) { return cos_(ft8_wrap_pi(x)); }
static inline float sqrtf(float x) { return x <= 0.0f ? 0.0f : sqrt_(x); }
static inline float fabsf(float x) { return x < 0.0f ? -x : x; }
static inline float floorf(float x) { int i = (int)x; return (float)(x < (float)i ? i - 1 : i); }
static inline float ceilf(float x) { int i = (int)x; return (float)(x > (float)i ? i + 1 : i); }
static inline float roundf(float x) { return x >= 0.0f ? floorf(x + 0.5f) : ceilf(x - 0.5f); }
static inline float log2f(float x) { return x <= 0.0f ? -100.0f : log2f_(x); }
static inline float log10f(float x) { return log2f(x) * 0.30102999566f; }
static inline float logf(float x) { return log2f(x) * 0.69314718056f; }
static inline float fmaxf(float a, float b) { return a > b ? a : b; }
static inline float fminf(float a, float b) { return a < b ? a : b; }

static inline float expf(float x)
{
    if (x < -80.0f) return 0.0f;
    if (x > 80.0f) x = 80.0f;
    float y = x * 1.44269504089f;
    int k = (int)floorf(y);
    float f = (y - (float)k) * 0.69314718056f;
    float p = 1.0f + f * (1.0f + f * (0.5f + f * (0.16666667f + f * 0.04166667f)));
    union { float f; uint32_t u; } u;
    u.f = p;
    int32_t exp_adj = ((int32_t)k) << 23;
    u.u = (uint32_t)((int32_t)u.u + exp_adj);
    return u.f;
}

static inline float erff(float x)
{
    float s = x < 0.0f ? -1.0f : 1.0f;
    float ax = fabsf(x);
    float t = 1.0f / (1.0f + 0.3275911f * ax);
    float y = 1.0f - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - 0.284496736f) * t + 0.254829592f) * t * expf(-ax * ax);
    return s * y;
}

static inline int isdigit(int c) { return c >= '0' && c <= '9'; }
static inline int isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static inline int isalnum(int c) { return isalpha(c) || isdigit(c); }
static inline int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static inline int toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 'a' + 'A') : c; }

static inline char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

static inline char *strcat(char *dst, const char *src)
{
    char *p = dst;
    while (*p) p++;
    while ((*p++ = *src++) != '\0') {}
    return dst;
}

static inline int atoi(const char *s)
{
    int sign = 1, val = 0;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }
    while (isdigit((unsigned char)*s)) {
        val = val * 10 + (*s - '0');
        s++;
    }
    return sign * val;
}

static inline int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vformat(buf, (int)size, fmt, ap);
    va_end(ap);
    return r;
}

static inline int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vformat(buf, 256, fmt, ap);
    va_end(ap);
    return r;
}

static inline double sin(double x) { return (double)sinf((float)x); }
static inline double cos(double x) { return (double)cosf((float)x); }
static inline double sqrt(double x) { return (double)sqrtf((float)x); }
static inline double floor(double x) { return (double)floorf((float)x); }
static inline void exit(int code) { (void)code; while (1) {} }

#define fprintf(...) ((void)0)
#define printf(...)  ((void)0)
#define stderr       ((void *)0)
#define malloc(x)    ((void *)0)
#define calloc(a,b)  ((void *)0)
#define free(x)      ((void)0)

#ifdef __cplusplus
}
#endif

#endif /* FT8_HOST_TEST */
#endif /* FT8_COMPAT_H */
