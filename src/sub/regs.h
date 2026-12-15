/* STM32L051 registers our sub-CPU program uses (RM0377). */
#ifndef SUB_REGS_H
#define SUB_REGS_H

#include <stdint.h>

#define REG32(a)        (*(volatile uint32_t *)(a))

/* RCC */
#define RCC_CR          REG32(0x40021000)
#define RCC_CFGR        REG32(0x4002100C)
#define RCC_APB2RSTR    REG32(0x40021024)
#define RCC_APB1RSTR    REG32(0x40021028)
#define RCC_IOPENR      REG32(0x4002102C)
#define RCC_AHBENR      REG32(0x40021030)
#define RCC_APB2ENR     REG32(0x40021034)
#define RCC_APB1ENR     REG32(0x40021038)
#define RCC_CCIPR       REG32(0x4002104C)

#define APB2_SYSCFG     (1u << 0)
#define APB2_ADC        (1u << 9)
#define APB2_SPI1       (1u << 12)
#define APB2_USART1     (1u << 14)
#define APB1_TIM2       (1u << 0)
#define APB1_TIM6       (1u << 4)
#define APB1_PWR        (1u << 28)
#define AHB_DMA         (1u << 0)

/* GPIO */
#define GPIOA           0x50000000u
#define GPIOB           0x50000400u
#define GPIOC           0x50000800u
#define GPIOD           0x50000C00u
#define GPIOH           0x50001C00u
#define MODER(p)        REG32((p) + 0x00)
#define OTYPER(p)       REG32((p) + 0x04)
#define OSPEEDR(p)      REG32((p) + 0x08)
#define PUPDR(p)        REG32((p) + 0x0C)
#define IDR(p)          REG32((p) + 0x10)
#define ODR(p)          REG32((p) + 0x14)
#define BSRR(p)         REG32((p) + 0x18)
#define AFRL(p)         REG32((p) + 0x20)
#define AFRH(p)         REG32((p) + 0x24)

/* pin @n of port @p as mode @m: 0 input, 1 output, 2 alternate, 3 analog */
static inline void pin_mode(uint32_t p, int n, uint32_t m)
{
    MODER(p) = (MODER(p) & ~(3u << (2 * n))) | m << (2 * n);
}

static inline void pin_set(uint32_t p, int n, int high)
{
    BSRR(p) = high ? 1u << n : 1u << (n + 16);
}

static inline int pin_get(uint32_t p, int n)
{
    return (int)(IDR(p) >> n & 1);
}

/* SYSCFG, EXTI */
#define SYSCFG_EXTICR2  REG32(0x4001000C)
#define SYSCFG_EXTICR4  REG32(0x40010014)
#define EXTI_IMR        REG32(0x40010400)
#define EXTI_RTSR       REG32(0x40010408)
#define EXTI_FTSR       REG32(0x4001040C)
#define EXTI_PR         REG32(0x40010414)

/* SPI1 */
#define SPI1_CR1        REG32(0x40013000)
#define SPI1_CR2        REG32(0x40013004)
#define SPI1_SR         REG32(0x40013008)
#define SPI1_DR         REG32(0x4001300C)

/* DMA1, channel n = 1..7 */
#define DMA_CCR(n)      REG32(0x40020008 + 0x14 * ((n) - 1))
#define DMA_CNDTR(n)    REG32(0x4002000C + 0x14 * ((n) - 1))
#define DMA_CPAR(n)     REG32(0x40020010 + 0x14 * ((n) - 1))
#define DMA_CMAR(n)     REG32(0x40020014 + 0x14 * ((n) - 1))
#define DMA_CSELR       REG32(0x400200A8)

/* ADC */
#define ADC_ISR         REG32(0x40012400)
#define ADC_CR          REG32(0x40012408)
#define ADC_CFGR1       REG32(0x4001240C)
#define ADC_CFGR2       REG32(0x40012410)
#define ADC_SMPR        REG32(0x40012414)
#define ADC_CHSELR      REG32(0x40012428)
#define ADC_DR          REG32(0x40012440)

/* timers */
#define TIM2            0x40000000u
#define TIM6            0x40001000u
#define TIM_CR1(t)      REG32((t) + 0x00)
#define TIM_SR(t)       REG32((t) + 0x10)
#define TIM_EGR(t)      REG32((t) + 0x14)
#define TIM_CCMR1(t)    REG32((t) + 0x18)
#define TIM_CCER(t)     REG32((t) + 0x20)
#define TIM_PSC(t)      REG32((t) + 0x28)
#define TIM_ARR(t)      REG32((t) + 0x2C)
#define TIM_CCR1(t)     REG32((t) + 0x34)

/* USART1 */
#define USART1_CR1      REG32(0x40013800)
#define USART1_CR2      REG32(0x40013804)
#define USART1_BRR      REG32(0x4001380C)
#define USART1_ISR      REG32(0x4001381C)
#define USART1_TDR      REG32(0x40013828)

/* PWR, core */
#define PWR_CR          REG32(0x40007000)
#define SYST_CSR        REG32(0xE000E010)
#define SYST_RVR        REG32(0xE000E014)
#define SYST_CVR        REG32(0xE000E018)
#define NVIC_ISER       REG32(0xE000E100)
#define NVIC_ICER       REG32(0xE000E180)
#define SCB_SCR         REG32(0xE000ED10)
#define SCB_AIRCR       REG32(0xE000ED0C)

#define IRQ_EXTI4_15    7

static inline void irq_on(void)  { __asm volatile ("cpsie i" ::: "memory"); }
static inline void irq_off(void) { __asm volatile ("cpsid i" ::: "memory"); }

#endif
