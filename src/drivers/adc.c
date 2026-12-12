/* The main CPU's A/D converter, single conversions, set up as the stock
 * firmware does. Its inputs AN0..AN7 are P1_8..P1_15 (docs/ic705/IO_MAP.md):
 * PHOTOL, IDL, FORL, REFL, SKYS, DSHK, MUDL (the microphone's keys), BTVIN. */
#include "adc.h"
#include "board.h"
#include "pins.h"

#define STBCR3      REG8(0xFCFE0420)        /* bit 1: cleared with the ADC's */
#define STBCR6      REG8(0xFCFE042C)        /* bit 7: ADC */
#define ADDR(ch)    REG16(0xE8005800 + 2 * (ch))    /* 10 bits in 15:6 */
#define ADCSR       REG16(0xE8005860)
#define ADCSR_ADF   (1u << 15)
#define ADCSR_ADST  (1u << 13)
#define ADCSR_CKS2  (2u << 6)               /* the stock firmware's clock select */

unsigned adc_read(int ch)
{
    static int ready;
    static uint16_t analog;                 /* pins of port 1 set up as inputs */
    uint16_t pin = 1u << (8 + ch);
    uint32_t cpsr;
    unsigned v;

    if (!ready) {
        STBCR3 &= ~0x02;                    /* as the stock firmware */
        STBCR6 &= ~0x80;                    /* ADC clock on */
        (void)STBCR6;
        delay_ms(1);
        ADCSR = 0;
        ready = 1;
    }
    if (!(analog & pin)) {                  /* analog input: function 1, PMC */
        PIPC(1) &= ~pin;
        PFC(1) &= ~pin;
        PFCE(1) &= ~pin;
        PFCAE(1) &= ~pin;
        PMC(1) |= pin;
        analog |= pin;
    }
    /* IRQs off for the conversion (a few us): three tasks read it (the
     * keys, the backlight, the transmit meters), and one switched away
     * from mid-conversion would read another's channel */
    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
    __asm__ volatile("cpsid i" ::: "memory");
    ADCSR = ADCSR_ADST | ADCSR_CKS2 | ch;   /* single mode, channel @ch */
    for (uint32_t t0 = ticks(); !(ADCSR & ADCSR_ADF);)
        if (ticks() - t0 > TICKS_PER_MS)
            break;
    v = ADDR(ch) >> 6;
    ADCSR = 0;                              /* ADF off */
    if (!(cpsr & 0x80))
        __asm__ volatile("cpsie i" ::: "memory");
    return v;
}
