/* The host tests' stand-ins for the hardware (host.c): regs.h and board.h
 * take these when not built for ARM. Also the checks every test uses. */
#ifndef HOST_H
#define HOST_H

#include <stdint.h>

/* Registers: each address its own 32-bit cell, zero until written. A test
 * sets what a driver reads (a pin level) and reads what it wrote. */
volatile void *host_reg(uint32_t addr);
#define REG8(a)  (*(volatile uint8_t *)host_reg(a))
#define REG16(a) (*(volatile uint16_t *)host_reg(a))
#define REG32(a) (*(volatile uint32_t *)host_reg(a))

/* The clock: each ticks() moves it on 10 us, so a driver's wait loops end;
 * delay_ms() moves it at once. */
extern uint32_t host_ticks;
static inline void ticks_start(void) {}
static inline uint32_t ticks(void) { return host_ticks += 60; }
static inline void delay_ms(uint32_t ms) { host_ticks += ms * 6000u; }

/* What say(), fail() and log_write() wrote, since host_text_clear() */
extern char host_text[4096];
void host_text_clear(void);
int host_text_has(const char *s);

/* The SD card: sd_read/sd_write on @size bytes at @image */
void host_card(uint8_t *image, uint32_t size);
/* The EEPROM: eeprom_read from @image (EEPROM_SIZE bytes), 0: no answer */
void host_eeprom(const uint8_t *image);

/* checks: on failure the file, line and values; check_done() prints the
 * count and gives main's return value */
extern int host_checks, host_failed;
int host_same(const char *a, const char *b);
#define CHECK(c) do { \
        host_checks++; \
        if (!(c)) { host_failed++; host_say_failed(__FILE__, __LINE__, #c, 0); } \
    } while (0)
#define CHECK_EQ(a, b) do { \
        long long a_ = (long long)(a), b_ = (long long)(b); \
        host_checks++; \
        if (a_ != b_) { host_failed++; host_say_differ(__FILE__, __LINE__, #a, a_, b_); } \
    } while (0)
#define CHECK_STR(a, b) do { \
        const char *a_ = (a), *b_ = (b); \
        host_checks++; \
        if (!host_same(a_, b_)) { host_failed++; host_say_str(__FILE__, __LINE__, #a, a_, b_); } \
    } while (0)
void host_say_failed(const char *file, int line, const char *what, const char *got);
void host_say_str(const char *file, int line, const char *what, const char *got,
                  const char *want);
void host_say_differ(const char *file, int line, const char *what, long long got, long long want);
int check_done(const char *name);

#endif
