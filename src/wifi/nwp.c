/* The Wi-Fi module's network processor (the NWP, a TI SimpleLink
 * CC3120-class part): its pins, its SPI link and the SimpleLink host
 * driver's port (port/ti/drivers/net/wifi/porting/user.h). Only the Wi-Fi
 * task (wifi.c) calls in here.
 *
 * Wiring [service manual, MAIN unit; the stock firmware E1.40]:
 *   P4_4..7   WI_SCK, WI_SS, WI_MOSI, WI_MISO: RSPI1. Stock runs it as
 *             master, 8-bit frames, SPI mode 0, SPBR 1 (16.7 MHz), with
 *             DMA [FW 0x20251824]. Here it is polled, and WI_SS is a GPIO
 *             held low over each whole read or write, as the host driver
 *             expects of a transfer.
 *   P2_0      WI_PWS, the module's supply switch (high on)
 *   P2_1      WI_NHIB, high: running, low: hibernating
 *   P2_4      WI_NRESET (low: reset)
 *   P2_5      WI_IRQ from the NWP, high while it has a message
 * Stock's power-up [FW 0x2024EE5C]: NRESET low, PWS high, 5 ms, NRESET
 * high, 25 ms, NHIB high; and down [0x2024EEC8]: NHIB and NRESET low,
 * 200 ms, PWS low. The host driver's sl_DeviceEnable/Disable is NHIB
 * alone, as stock's [0x20251E84: NHIB high, 50 ms; 0x20251E98: low,
 * 10 ms].
 *
 * The IRQ line is an interrupt, TINT29 [service manual p85: WI_IRQ, ball
 * E22, P2_5; the stock firmware's pin interrupt], level, high while the
 * NWP has a message. Its handler masks it and wakes the Wi-Fi task, which
 * hands the message to the driver (irq_poll) and unmasks it again once
 * read; so a task waiting for the NWP (nwp_sync_wait, nwp_wait) sleeps
 * until it answers, neither polling nor waiting out a whole tick. */
#define LOG_TAG "nwp"
#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "log.h"
#include "irq.h"
#include "pins.h"
#include "nwp.h"
#include <ti/drivers/net/wifi/simplelink.h>

#define STBCR10     REG8(0xFCFE043C)
#define MSTP_RSPI1  (1u << 6)

#define RSPI1       0xE800D000u
#define SPCR        REG8(RSPI1 + 0x00)
#define SSLP        REG8(RSPI1 + 0x01)
#define SPPCR       REG8(RSPI1 + 0x02)
#define SPDR8       REG8(RSPI1 + 0x04)
#define SPSCR       REG8(RSPI1 + 0x08)
#define SPBR        REG8(RSPI1 + 0x0A)
#define SPDCR       REG8(RSPI1 + 0x0B)
#define SPCKD       REG8(RSPI1 + 0x0C)
#define SSLND       REG8(RSPI1 + 0x0D)
#define SPND        REG8(RSPI1 + 0x0E)
#define SPCMD0      REG16(RSPI1 + 0x10)
#define SPBFCR      REG8(RSPI1 + 0x20)
#define SPBFDR      REG16(RSPI1 + 0x22)
#define SPCR_MSTR   0x08
#define SPCR_SPE    0x40
#define RX_COUNT    (SPBFDR & 0x3F)

#define PWS         (1u << 0)           /* P2 */
#define NHIB        (1u << 1)
#define NRESET      (1u << 4)
#define IRQ         (1u << 5)
#define SCK         (1u << 4)           /* P4 */
#define SS          (1u << 5)
#define MOSI        (1u << 6)
#define MISO        (1u << 7)

#define TINT29      (416 + 29)          /* P2_5's pin interrupt: GIC ID 416 + n for TINTn */

static P_EVENT_HANDLER irq_handler;
static void *irq_value;
static volatile int irq_masked = 1;
static int powered;
static TaskHandle_t waiter;             /* the Wi-Fi task: the interrupt wakes it */

/* the line high: masked until the task has read the message, the task
 * woken */
static void tint_isr(void)
{
    BaseType_t woken = pdFALSE;

    irq_enable(TINT29, 0);
    if (waiter)
        vTaskNotifyGiveFromISR(waiter, &woken);
    portYIELD_FROM_ISR(woken);
}

/* the interrupt again, once the driver has taken what the line said (a
 * line still high: at once again) */
static void rearm(void)
{
    if (powered)
        irq_enable(TINT29, 1);
}

static void out_pin(int port, uint16_t bit, int level)
{
    PSR(port) = (uint32_t)bit << 16 | (level ? bit : 0);
    pins_gpio(port, bit);
    pins_output(port, bit, level);
}

static void set_pin(int port, uint16_t bit, int level)
{
    PSR(port) = (uint32_t)bit << 16 | (level ? bit : 0);
}

uint32_t nwp_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* RSPI1 as stock sets it up, but polled */
static void rspi1_on(void)
{
    STBCR10 &= ~MSTP_RSPI1;
    (void)STBCR10;
    SPCR = 0;
    SPCR = SPCR_MSTR;
    SPPCR = 0x20;
    SPBR = 1;
    SPDCR = 0x20;
    SPCKD = 0;
    SSLND = 0;
    SPND = 0;
    SPSCR = 0;
    SPCMD0 = 0x0700;                    /* 8 bits, MSB first, mode 0 */
    SPBFCR = 0xF0;                      /* both FIFOs reset */
    SPBFCR = 0x30;
    SSLP = 0;
    out_pin(4, SS, 1);
    pins_function(4, SCK | MOSI | MISO, 2);
    SPCR = SPCR_MSTR | SPCR_SPE;
}

static void rspi1_off(void)
{
    SPCR = 0;
    pins_gpio(4, SCK | MOSI | MISO | SS);
    pins_input(4, SCK | MOSI | MISO | SS);
    STBCR10 |= MSTP_RSPI1;
    (void)STBCR10;
}

void nwp_power(int on)
{
    if (on == powered)
        return;
    if (on) {
        waiter = xTaskGetCurrentTaskHandle();
        pins_gpio(2, IRQ);
        pins_input(2, IRQ);
        irq_attach(TINT29, tint_isr, IRQ_PRIO_DEFAULT, IRQ_LEVEL);
        out_pin(2, NHIB, 0);
        out_pin(2, NRESET, 0);
        out_pin(2, PWS, 1);
        vTaskDelay(pdMS_TO_TICKS(5));
        set_pin(2, NRESET, 1);
        vTaskDelay(pdMS_TO_TICKS(25));
        rspi1_on();
    } else {
        irq_detach(TINT29);
        set_pin(2, NHIB, 0);
        set_pin(2, NRESET, 0);
        rspi1_off();
        vTaskDelay(pdMS_TO_TICKS(200));
        set_pin(2, PWS, 0);
    }
    powered = on;
    LOGI("module %s", on ? "powered" : "off");
}

/* as TI's NwpPowerOn: the NWP woken, its interrupt taken from now on */
void nwp_enable(void)
{
    irq_masked = 0;
    set_pin(2, NHIB, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

void nwp_disable(void)
{
    irq_masked = 1;
    set_pin(2, NHIB, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
}

Fd_t nwp_if_open(char *name, unsigned long flags)
{
    (void)name;
    (void)flags;
    return powered ? 1 : -1;
}

int nwp_if_close(Fd_t fd)
{
    (void)fd;
    return 0;
}

/* one byte each way; -1 if the RSPI did not answer. The byte takes half a
 * microsecond; the time limit is long only because this task may lose the
 * CPU (the GUI, the power task). It starts after the byte is written: a
 * clock started before it, and the task preempted in between, timed the
 * byte out at its first look, still on its way; the driver's frame came
 * out short and it aborted [radio, 2026-12-13] */
static int xfer(uint8_t out)
{
    uint32_t t0;

    SPDR8 = out;
    t0 = ticks();
    while (RX_COUNT == 0)
        if (ticks() - t0 > 2 * TICKS_PER_MS && RX_COUNT == 0)
            return -1;
    return SPDR8;
}

int nwp_if_read(Fd_t fd, unsigned char *buf, int len)
{
    int i;

    set_pin(4, SS, 0);
    for (i = 0; i < len; i++) {
        int b = xfer(0xFF);             /* the NWP ignores what comes in now */

        if (b < 0) {
            LOGW("SPI read: %d of %d bytes, then no answer", i, len);
            break;
        }
        buf[i] = (unsigned char)b;
    }
    set_pin(4, SS, 1);
    return i;
}

int nwp_if_write(Fd_t fd, unsigned char *buf, int len)
{
    int i;

    set_pin(4, SS, 0);
    for (i = 0; i < len; i++)
        if (xfer(buf[i]) < 0) {
            LOGW("SPI write: %d of %d bytes, then no answer", i, len);
            break;
        }
    set_pin(4, SS, 1);
    return i;
}

int nwp_irq_register(P_EVENT_HANDLER handler, void *value)
{
    irq_handler = handler;
    irq_value = value;
    return 0;
}

void nwp_irq_mask(void)
{
    irq_masked = 1;
}

void nwp_irq_unmask(void)
{
    irq_masked = 0;
}

int nwp_irq_line(void)
{
    return powered && (PPR(2) & IRQ) != 0;
}

/* the "interrupt": the driver's handler while the line is high and it
 * takes interrupts (it masks them until it has read the message) */
static void irq_poll(void)
{
    if (irq_handler && !irq_masked && nwp_irq_line())
        irq_handler(irq_value);
}

void nwp_poll(void)
{
    irq_poll();
    _SlNonOsHandleSpawnTask();
    rearm();
}

void nwp_wait(uint32_t ms)
{
    rearm();
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ms));
}

void nwp_wake(void)
{
    if (waiter)
        xTaskNotifyGive(waiter);
}

/* the driver waits for @obj (a count) up to @ms: meanwhile the NWP's
 * messages are read and the driver's queued work runs. 0 when it came. */
int nwp_sync_wait(volatile uint32_t *obj, uint32_t ms)
{
    uint32_t t0 = nwp_ms();

    for (;;) {
        if (*obj) {
            (*obj)--;
            return 0;
        }
        if (ms == 0)                    /* SL_OS_NO_WAIT */
            return -1;
        irq_poll();
        tiDriverSpawnCallback();
        if (*obj)
            continue;
        if (ms != 0xFFFFFFFFu && nwp_ms() - t0 >= ms)      /* SL_OS_WAIT_FOREVER */
            return -1;
        /* until the interrupt says the NWP has answered; a tick at most,
         * should it be missed */
        rearm();
        ulTaskNotifyTake(pdTRUE, 1);
    }
}
