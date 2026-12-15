/* Our sub-CPU program (STM32L051R8, IC901). First step: the frame only.
 *
 * It starts, keeps the independent watchdog fed and can hand the chip back
 * to Icom's loader. The jobs of Icom's program (the ARM's link, keys,
 * backlight, LEDs, the FPGA's frequency word, the LMX2571) come next, from
 * docs/ic705/SUBCPU.md.
 */
#include <stdint.h>

#define REG32(a)        (*(volatile uint32_t *)(a))

#define IWDG_KR         REG32(0x40003000)
#define IWDG_PR         REG32(0x40003004)
#define IWDG_RLR        REG32(0x40003008)
#define IWDG_SR         REG32(0x4000300C)

#define AIRCR           REG32(0xE000ED0C)
#define LOADER_WORD     REG32(0x20001C00)   /* see start.S, link.ld */
#define LOADER_MAGIC    0x4C4F4144u

/* The version the loader and the ARM can read: the word at 0x0800FFF8
 * points here. Same shape as Icom's "1.20-E00". */
static const char version[16] __attribute__((used, aligned(4))) = "9.00-O00";

/* The tail the loader reads (link.ld): FFF0 unused, FFF4 the loader's own
 * version string, FFF8 ours, FFFC "Icom Inc" (non-zero: run the program). */
__attribute__((section(".tail"), used))
static const uint32_t tail[4] = {
    0x00000000, 0x08000EF8, (uint32_t)version, 0x08000F4C,
};

static void watchdog_start(void)
{
    IWDG_KR = 0xCCCC;                       /* start; cannot be stopped */
    IWDG_KR = 0x5555;                       /* unlock PR, RLR */
    IWDG_PR = 3;                            /* LSI (~37 kHz) / 32 */
    IWDG_RLR = 2300;                        /* about 2 s */
    while (IWDG_SR & 3)
        ;
    IWDG_KR = 0xAAAA;
}

static void watchdog_feed(void)
{
    IWDG_KR = 0xAAAA;
}

/* For the ARM's "fb a2 a2": restart through entry(), which then enters
 * the loader's update mode from a clean reset. */
void sub_to_loader(void)
{
    LOADER_WORD = LOADER_MAGIC;
    __asm volatile ("dsb");
    AIRCR = 0x05FA0004;
    for (;;)
        ;
}

#define RCC_IOPENR      REG32(0x4002102C)
#define GPIOA_MODER     REG32(0x50000000)
#define GPIOA_BSRR      REG32(0x50000018)

static void delay(volatile uint32_t n)
{
    while (n--)
        ;
}

int main(void)
{
    watchdog_start();
    /* For now only a sign of life: the RX LED (PA11) blinks. */
    RCC_IOPENR |= 1u << 0;
    GPIOA_MODER = (GPIOA_MODER & ~(3u << 22)) | (1u << 22);
    for (int n = 0;; n++) {
        GPIOA_BSRR = (n & 1) ? 1u << 11 : 1u << 27;
        watchdog_feed();
        delay(200000);
#ifdef TEST_TO_LOADER
        if (n == 6)                     /* the way into the loader, tested */
            sub_to_loader();
#endif
    }
}
