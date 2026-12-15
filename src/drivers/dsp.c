/* The main DSP (ADSP-21478 SHARC) and the FPGA, brought up the way the
 * stock firmware (E1.40) does it; addresses below are in its main image.
 * Everything is polled: no interrupts, no DMA. Details in docs/ic705/DSP.md.
 *
 * Wiring (DSP.md, "ARM pins"):
 *   RSPI3 P3_0..3   DSPCK, DSPCS, DSPR, DSPX: the SHARC's SPI port, and the FPGA
 *   RSPI4 P4_0..3   RBT_*: the DSP/FPGA image flash (IC553), and the FPGA's
 *                   DCLK/DATA0 (DATA0 is the flash's output)
 *   P2_2  out       RBT_CFG, FPGA nCONFIG
 *   P2_3  in        RBT_ST, FPGA nSTATUS
 *   P2_7  in        RBT_BT, FPGA CONF_DONE
 *   P7_3  out       PSVS (the stock firmware keeps it high)
 *   P7_5  out       DRESD, SHARC RESET (low = reset)
 *   P7_6  in        HSK0: while booting "go on", later "I have data for you"
 *   P7_7  in        HSK1: high while the SHARC loads, high again once it runs
 *   P10_6 out       RESL, high while the radio is on (the RF/PA/DSP latches)
 *
 * The FPGA [0x2011D1D4]: nCONFIG low, READ at 0x180008 on RSPI4 in 8-bit
 * mode with the chip select kept, nCONFIG high, then the flash's output is
 * clocked into the FPGA until CONF_DONE.
 *
 * The SHARC [0x2011D3E0]: boot word 02000090 on RSPI3 (to the FPGA, the
 * SHARC is still in reset), READ at 0x040008 on RSPI4 in 32-bit mode,
 * SHARC out of reset, then FFFFFFFF words clock the program out of the
 * flash, paced by P7_6, until P7_7 goes low; boot word 020000A0, and P7_7
 * high means it runs.
 *
 * RSPI3 [0x20118E00, 0x2011913C]: a word is four bytes written to SPDR with
 * SPE on, the four bytes that came back read, SPE off.
 *
 * Images from RAM (read from the SD card) instead of the flash: the flash
 * stays deselected, so its output is high-impedance, and the ARM drives
 * that line, RBT_DI (P4_3), itself as a GPIO output, with RBT_CK (P4_0) as
 * the clock. The FPGA and the SHARC get the same bits they would get from
 * the flash: the bytes in order, each MSB first, SPI mode 0. Not in the
 * stock firmware. */
#define LOG_TAG "dsp"
#include "board.h"
#include "dsp.h"
#include "lib.h"
#include "log.h"
#include "mmu.h"
#include "pins.h"

#define STBCR10     REG8(0xFCFE043C)
#define MSTP_RSPI3  (1u << 4)
#define MSTP_RSPI4  (1u << 3)
#define PSR(n)      REG32(0xFCFE3100 + 4 * (n))     /* high half: which bits */

#define RSPI3       0xE800E000u
#define RSPI4       0xE800E800u
#define SPCR(b)     REG8((b) + 0x00)
#define SSLP(b)     REG8((b) + 0x01)
#define SPPCR(b)    REG8((b) + 0x02)
#define SPSR(b)     REG8((b) + 0x03)
#define SPDR8(b)    REG8((b) + 0x04)
#define SPDR32(b)   REG32((b) + 0x04)
#define SPSCR(b)    REG8((b) + 0x08)
#define SPBR(b)     REG8((b) + 0x0A)
#define SPDCR(b)    REG8((b) + 0x0B)
#define SPCKD(b)    REG8((b) + 0x0C)
#define SSLND(b)    REG8((b) + 0x0D)
#define SPND(b)     REG8((b) + 0x0E)
#define SPCMD0(b)   REG16((b) + 0x10)
#define SPBFCR(b)   REG8((b) + 0x20)
#define SPBFDR(b)   REG16((b) + 0x22)
#define SPCR_MSTR   0x08
#define SPCR_SPE    0x40
#define RX_COUNT(b) (SPBFDR(b) & 0x3F)

#define NCONFIG     (1u << 2)       /* P2 */
#define NSTATUS     (1u << 3)
#define CONF_DONE   (1u << 7)
#define PSVS        (1u << 3)       /* P7 */
#define DRESD       (1u << 5)
#define HSK0        (1u << 6)
#define HSK1        (1u << 7)
#define DSP_PD      (1u << 14)      /* P7: the C5517 (DV DSP) GP16/INT0 */
#define DRESDD      (1u << 8)       /* P4: the C5517's reset, low = in reset */
#define RESL        (1u << 6)       /* P10 */
#define RTD         (1u << 5)       /* P0 */

#define FPGA_AT     0x180008u       /* bitstream, after its 8-byte tag */
#define FPGA_MAX    0x80000u
#define SHARC_AT    0x040008u       /* SHARC program, after its tag */
#define SHARC_MAX   0x40000u

#define TICKS_PER_US (TICKS_PER_MS / 1000)

static void delay_us(uint32_t us)
{
    uint32_t t0 = ticks();

    while (ticks() - t0 < us * TICKS_PER_US)
        ;
}

/* wait until (@reg & @mask) == @want, at most @ms; 1 if it came */
static int wait16(volatile uint16_t *reg, uint16_t mask, uint16_t want, uint32_t ms)
{
    uint32_t t0 = ticks();

    while ((*reg & mask) != want)
        if (ticks() - t0 > ms * TICKS_PER_MS)
            return 0;
    return 1;
}

static int wait_rx(uint32_t base, unsigned n)
{
    uint32_t t0 = ticks();

    while (RX_COUNT(base) < n)
        if (ticks() - t0 > 10 * TICKS_PER_MS)
            return 0;
    return 1;
}

static void out_pin(int port, uint16_t bit, int level)
{
    PSR(port) = (uint32_t)bit << 16 | (level ? bit : 0);
    pins_gpio(port, bit);
    pins_output(port, bit, level);      /* PM, with interrupts off (pins.h) */
}

static void in_pin(int port, uint16_t bit)
{
    pins_gpio(port, bit);
    pins_input(port, bit);
}

static void rspi3_command(void);

void dsp_pins(void)
{
    STBCR10 &= ~MSTP_RSPI3;
    (void)STBCR10;
    /* The C5517 (DV DSP) held in reset: we do not use it (the vocoders
     * run on the ARM). Left an input, P4_8 reads low but does not hold
     * it: the C5517 then tries to boot as SPI master from RBT_*_DV, which
     * only stock's FPGA connects, and until it has booted it holds BCLK
     * low, so none of the SHARC's SPORTs gets a frame [HW, 2026-12-15:
     * docs/fpga/PLAN.md, step 12]. */
    out_pin(4, DRESDD, 0);
    out_pin(10, RESL, 1);
    out_pin(2, NCONFIG, 1);
    in_pin(2, NSTATUS);
    in_pin(2, CONF_DONE);
    out_pin(7, PSVS, 1);
    out_pin(7, DRESD, 0);
    in_pin(7, HSK0);
    in_pin(7, HSK1);
    in_pin(0, RTD);
    rspi3_command();
}

/* RSPI3 as 0x20119304 sets it up for the FPGA's and the SHARC's commands:
 * bytes, mode 0, DSPCS its select. The clock: P1 66.67 MHz / (2 x (SPBR 1
 * + 1) x 2^BRDV 3, SPCMD0 bits 3..2) = 2.08 MHz */
static void rspi3_command(void)
{
    pins_function(3, 0x000F, 8);
    SPCR(RSPI3) = 0;
    SPCR(RSPI3) = SPCR_MSTR;
    SPPCR(RSPI3) = 0x20;
    SPBR(RSPI3) = 1;
    SPDCR(RSPI3) = 0x20;
    SPCKD(RSPI3) = 0;
    SSLND(RSPI3) = 0;
    SPND(RSPI3) = 0;
    SPSCR(RSPI3) = 0;
    SPCMD0(RSPI3) = 0xE70C;
    SPBFCR(RSPI3) = 0xF2;               /* both FIFOs reset */
    SPBFCR(RSPI3) = 0x32;
    SSLP(RSPI3) = 0;
    SPCR(RSPI3) = SPCR_MSTR;
}

/* RSPI4 on [0x2011CDEC]: @wide 1 for 32-bit frames (the SHARC's boot),
 * 0 for bytes (the FPGA); the chip select stays low between frames */
static void rspi4_on(int wide)
{
    STBCR10 &= ~MSTP_RSPI4;
    (void)STBCR10;
    SPCR(RSPI4) = 0;
    SSLP(RSPI4) = 0;
    SPPCR(RSPI4) = 0x20;
    SPCKD(RSPI4) = 0;
    SSLND(RSPI4) = 0;
    SPND(RSPI4) = 0;
    SPSCR(RSPI4) = 0;
    SPBR(RSPI4) = wide ? 1 : 0;
    SPDCR(RSPI4) = wide ? 0x60 : 0x20;
    SPCMD0(RSPI4) = wide ? 0x0380 : 0x0780;
    SPBFCR(RSPI4) = 0xF0;
    SPBFCR(RSPI4) = 0x30;
    pins_function(4, 0x000F, 7);       /* PFC 0, PFCE 1, PFCAE 1 */
}

/* RSPI4 off and its pins back to inputs [0x2011D128]: the flash is the
 * FPGA's and the SHARC's from then on */
static void rspi4_off(void)
{
    uint32_t c;

    SPCR(RSPI4) = 0;
    pins_gpio(4, 0x000F);
    c = pins_irq_off();                 /* port 4 is the BT task's too (pins.h) */
    PFC(4) &= ~0x000F;
    PFCE(4) &= ~0x000F;
    PFCAE(4) &= ~0x000F;
    PBDC(4) &= ~0x000F;
    pins_irq_restore(c);
    STBCR10 |= MSTP_RSPI4;
    (void)STBCR10;
}

static int byte4(uint8_t b)
{
    SPDR8(RSPI4) = b;
    if (!wait_rx(RSPI4, 1))
        return -1;
    return SPDR8(RSPI4);
}

/* a command and @n bytes back from the image flash, bytes mode;
 * diagnostics only, with the FPGA not configured */
int dsp_flash(const uint8_t *cmd, int ncmd, uint8_t *buf, int n)
{
    int e = DSP_OK;

    rspi4_on(0);
    SPCR(RSPI4) = SPCR_SPE | SPCR_MSTR;
    for (int i = 0; i < ncmd + n; i++) {
        int b = byte4(i < ncmd ? cmd[i] : 0xFF);

        if (b < 0) {
            e = DSP_SPI_TIMEOUT;
            break;
        }
        if (i >= ncmd)
            buf[i - ncmd] = b;
    }
    rspi4_off();
    return e;
}

/* The same by GPIO, without the RSPI: P4_0 clock, P4_1 select, P4_2 out,
 * mode 0, about 50 kHz. Every pin of P4 is sampled at each clock, so
 * @pins[p] collects the bytes pin p gave (n bytes each, at most 4);
 * @idle and @selected are PPR4 before and after the select goes low. */
void dsp_flash_bb(const uint8_t *cmd, int ncmd, int n,
                  uint8_t pins[16][4], uint16_t *idle, uint16_t *selected)
{
    rspi4_off();
    STBCR10 &= ~MSTP_RSPI4;             /* rspi4_off stops it; harmless */
    out_pin(4, 1u << 0, 0);
    out_pin(4, 1u << 1, 1);
    out_pin(4, 1u << 2, 0);
    in_pin(4, 1u << 3);
    delay_us(100);
    *idle = PPR(4);
    PSR(4) = 2u << 16;                  /* select low */
    delay_us(20);
    *selected = PPR(4);
    memset(pins, 0, 16 * 4);
    for (int i = 0; i < ncmd + n; i++) {
        uint8_t out = i < ncmd ? cmd[i] : 0xFF;

        for (int b = 7; b >= 0; b--) {
            PSR(4) = 4u << 16 | (out >> b & 1 ? 4u : 0);
            delay_us(10);
            PSR(4) = 1u << 16 | 1u;     /* clock high: sample */
            delay_us(5);
            uint16_t v = PPR(4);
            if (i >= ncmd)
                for (int p = 0; p < 16; p++)
                    pins[p][i - ncmd] |= (v >> p & 1) << b;
            delay_us(5);
            PSR(4) = 1u << 16;          /* clock low */
        }
    }
    PSR(4) = 2u << 16 | 2u;             /* deselect */
    delay_us(10);
    pins_input(4, 0x000F);
    STBCR10 |= MSTP_RSPI4;
    (void)STBCR10;
}

/* ------------------------------------------------ images from RAM */

#define CK  (1u << 0)                   /* P4_0, RBT_CK */
#define CS  (1u << 1)                   /* P4_1, RBT_CS: the flash's CE#, the SHARC's select */
#define DO  (1u << 2)                   /* P4_2, RBT_DO: the flash's SI */
#define DI  (1u << 3)                   /* P4_3, RBT_DI: DATA0, the SHARC's boot data */

static void bb_byte(uint8_t b);

/* The clock and the data line ours. @select 0: RBT_CS high, the flash
 * deselected and silent (the FPGA's DATA0 needs no select). @select 1:
 * RBT_CS low, as the SHARC's SPI slave boot needs it (through the FPGA);
 * the flash is then given the opcode 00, which it does not know, so it
 * keeps its output off until the select goes high again. */
static void bb_on(int select)
{
    rspi4_off();
    out_pin(4, CS, 1);
    out_pin(4, CK, 0);
    out_pin(4, DO, 0);
    out_pin(4, DI, 1);
    if (select) {
        delay_us(10);
        PSR(4) = CS << 16;              /* selected */
        delay_us(10);
        bb_byte(0x00);                  /* the opcode, on DO: 00 */
    }
}

static void bb_off(void)
{
    PSR(4) = CS << 16 | CS;             /* deselected */
    delay_us(10);
    pins_input(4, CK | CS | DO | DI);
}

/* a byte, MSB first: the data set with the clock low, taken as it rises.
 * Each PSR write sets the bits named in its high half. */
static void bb_byte(uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        PSR(4) = (CK | DI) << 16 | (b >> i & 1 ? DI : 0);
        PSR(4) = CK << 16 | CK;
    }
    PSR(4) = CK << 16;
}

/* The FPGA's bitstream, fast: @n bytes from @p, each MSB first, two port
 * writes a bit as bb_byte() makes them (data with the clock low, then the
 * clock high: the FPGA takes DATA0 as DCLK rises).
 *
 * Speed comes from two things. The writes go to the ports' Device-memory
 * view (MMU_PORTS_FAST, lib/mmu.c): the CPU leaves each one in the write
 * buffer and goes on, where the strongly-ordered view of the other
 * drivers waits about 300 ns for the bus each time (1.67 s for the
 * 349 KB bitstream). Device writes still reach the port one by one, in
 * order, so the clock and data edges stay as written. And the loop is
 * unrolled: DI is bit 3, so bit i of the byte lands there shifted by
 * (3 - i). Measured: 1.02 s for the bitstream, about 180 ns a write,
 * which is the bus taking them (the write buffer is full all the time);
 * the FPGA's DCLK may run much faster than that. RSPI4 reads the flash's
 * copy in 0.46 s, but RSPI4 can not drive DATA0: it is its MISO pin.
 *
 * Without the MMU (BOOT.BIN's console) the real address is used. The
 * dsb at the end: all of it out at the port before the caller reads
 * CONF_DONE through the other view. */
static void bb_bytes_fast(const uint8_t *p, uint32_t n)
{
    volatile uint32_t *psr = mmu_enabled()
        ? (volatile uint32_t *)(MMU_PORTS_FAST + (0xFCFE3100u + 4 * 4 - 0xFCF00000u))
        : &PSR(4);
    const uint32_t lo = (CK | DI) << 16;        /* clock low, data written */
    const uint32_t hi = CK << 16 | CK;          /* clock high */

    while (n--) {
        uint32_t b = *p++;

        *psr = lo | (b >> 4 & DI);  *psr = hi;  /* bit 7 */
        *psr = lo | (b >> 3 & DI);  *psr = hi;
        *psr = lo | (b >> 2 & DI);  *psr = hi;
        *psr = lo | (b >> 1 & DI);  *psr = hi;
        *psr = lo | (b      & DI);  *psr = hi;
        *psr = lo | (b << 1 & DI);  *psr = hi;
        *psr = lo | (b << 2 & DI);  *psr = hi;
        *psr = lo | (b << 3 & DI);  *psr = hi;  /* bit 0 */
    }
    *psr = CK << 16;                            /* clock low */
    __asm__ volatile("dsb" ::: "memory");
}

/* byte @at of an image; past its end FF, as erased flash reads */
static uint8_t image_byte(const struct dsp_image *img, uint32_t at)
{
    return at < img->size ? img->data[at] : 0xFF;
}

uint8_t dsp_fpga_head[16];             /* the first bytes read back that are not FF */
uint32_t dsp_fpga_head_at, dsp_fpga_data; /* where they start; how many are not FF */

static void boot_word(int n, int b);

int dsp_fpga_config(uint32_t *bytes, const struct dsp_image *img)
{
    static const uint8_t read_cmd[4] = {
        0x03, FPGA_AT >> 16 & 0xFF, FPGA_AT >> 8 & 0xFF, FPGA_AT & 0xFF
    };
    uint32_t n = 0;
    int e = DSP_OK;

    *bytes = 0;
    dsp_fpga_data = dsp_fpga_head_at = 0;
    memset(dsp_fpga_head, 0, sizeof dsp_fpga_head);
    out_pin(2, NCONFIG, 1);
    if (!wait16(&PPR(2), NSTATUS, NSTATUS, 100))
        return DSP_NO_NSTATUS;
    PSR(2) = NCONFIG << 16;             /* nCONFIG low: configuration cleared */
    if (!wait16(&PPR(2), NSTATUS, 0, 100)) {
        PSR(2) = NCONFIG << 16 | NCONFIG;
        return DSP_NSTATUS_STUCK;
    }
    if (img) {
        bb_on(0);
    } else {
        rspi4_on(0);
        SPCR(RSPI4) = SPCR_SPE | SPCR_MSTR;
        for (int i = 0; i < 4; i++)
            if (byte4(read_cmd[i]) < 0) {
                e = DSP_SPI_TIMEOUT;
                goto out;
            }
    }
    PSR(2) = NCONFIG << 16 | NCONFIG;   /* nCONFIG high: the FPGA takes DATA0 */
    if (!wait16(&PPR(2), NSTATUS, NSTATUS, 100)) {
        e = DSP_NSTATUS_STUCK;
        goto out;
    }
    e = DSP_NO_CONF_DONE;
    if (img) {
        /* the image 256 bytes at a time, CONF_DONE looked at after each
         * (as the flash path below does), then FF up to FPGA_MAX */
        for (n = 0; n < FPGA_MAX; ) {
            uint32_t k = n < img->size ? img->size - n : 1;

            if (k > 256)
                k = 256;
            if (n < img->size) {
                for (uint32_t i = 0; i < k; i++) {
                    uint8_t b = img->data[n + i];

                    if (b != 0xFF) {
                        if (dsp_fpga_data < sizeof dsp_fpga_head) {
                            if (!dsp_fpga_data)
                                dsp_fpga_head_at = n + i;
                            dsp_fpga_head[dsp_fpga_data] = b;
                        }
                        dsp_fpga_data++;
                    }
                }
                bb_bytes_fast(img->data + n, k);
            } else {
                bb_byte(0xFF);
            }
            n += k;
            if (PPR(2) & CONF_DONE) {
                for (int i = 0; i < 64; i++)    /* clocks for the FPGA's start-up */
                    bb_byte(0xFF);
                e = DSP_OK;
                break;
            }
        }
    } else for (n = 0; n < FPGA_MAX; n++) {   /* from the flash */
        int b = byte4(0xFF);

        if (b < 0) {
            e = DSP_SPI_TIMEOUT;
            break;
        }
        if (b != 0xFF) {
            if (dsp_fpga_data < sizeof dsp_fpga_head) {
                if (!dsp_fpga_data)
                    dsp_fpga_head_at = n;
                dsp_fpga_head[dsp_fpga_data] = b;
            }
            dsp_fpga_data++;
        }
        if ((n & 0xFF) == 0 && (PPR(2) & CONF_DONE)) {
            for (int i = 0; i < 64; i++)    /* clocks for the FPGA's start-up */
                byte4(0xFF);
            e = DSP_OK;
            break;
        }
    }
    if (e == DSP_NO_CONF_DONE && (PPR(2) & CONF_DONE))
        e = DSP_OK;
out:
    *bytes = n;
    if (img)
        bb_off();
    else
        rspi4_off();
    if (e == DSP_OK) {
        delay_ms(100);                  /* as the stock firmware waits */
        boot_word(3, 0);                /* 02000030, as stock sends it next */
        /* then P7_14 (DSP_PD) low, as the stock firmware does here
         * (DSP_BOOT.md, step 3). Needed: with it high the SHARC loads but
         * never reports running after 020000A0 [HW, 2026-12-10: a cold
         * start failed until "mw" pulled it low by hand]. */
        delay_ms(1);
        out_pin(7, DSP_PD, 0);
    }
    return e;
}

/* One 32-bit word out on RSPI3, the word that came back. IRQs are off for
 * the word and its gap (about 60 us), so a word from the console's "dsp w"
 * and one from the receiver's task can not interleave byte by byte. */
uint32_t dsp_word(uint32_t w)
{
    uint32_t r = 0, cpsr;

    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
    __asm__ volatile("cpsid i" ::: "memory");
    SPCR(RSPI3) = SPCR_SPE | SPCR_MSTR;
    SPDR8(RSPI3) = w >> 24;
    SPDR8(RSPI3) = w >> 16;
    SPDR8(RSPI3) = w >> 8;
    SPDR8(RSPI3) = w;
    if (wait_rx(RSPI3, 4))
        for (int i = 0; i < 4; i++)
            r = r << 8 | SPDR8(RSPI3);
    SPCR(RSPI3) = SPCR_MSTR;
    delay_us(50);
    if (!(cpsr & 0x80))                 /* IRQs back on only if they were */
        __asm__ volatile("cpsie i" ::: "memory");
    return r;
}

int dsp_has_data(void)
{
    return !!(PPR(7) & HSK0);
}

int dsp_wait_data(uint32_t us)
{
    uint32_t t0 = ticks();

    while (!(PPR(7) & HSK0))
        if (ticks() - t0 > us * TICKS_PER_US)
            return 0;
    return 1;
}

int dsp_wait_idle(uint32_t us)
{
    uint32_t t0 = ticks();

    while (PPR(7) & HSK0)
        if (ticks() - t0 > us * TICKS_PER_US)
            return 0;
    return 1;
}

void dsp_pause_us(uint32_t us)
{
    delay_us(us);
}

int dsp_running(void)
{
    return !!(PPR(7) & HSK1);
}

static void boot_word(int n, int b)
{
    dsp_word(0x02000000u | (uint32_t)b << 7 | (uint32_t)n << 4);
}

int dsp_from_sd;                        /* the SHARC runs a program from RAM, not the flash's */
struct dsp_trace dsp_trace[DSP_TRACE_MAX];
int dsp_boot_spbr = 1, dsp_boot_gap_us;    /* experiments: clock divider, pause per word */
int dsp_trace_n;

/* note P7_6/P7_7 when they change: @bytes sent so far, @phase 0 loading,
 * 1 after the run word */
static void trace(uint16_t *last, uint32_t bytes, int phase, uint32_t t0)
{
    uint16_t now = PPR(7) & (HSK0 | HSK1 | DRESD);

    if (now == *last || dsp_trace_n >= DSP_TRACE_MAX)
        return;
    *last = now;
    dsp_trace[dsp_trace_n].us = (ticks() - t0) / TICKS_PER_US;
    dsp_trace[dsp_trace_n].bytes = bytes;
    dsp_trace[dsp_trace_n].pins = (uint8_t)(now >> 5 | phase << 4);
    dsp_trace_n++;
}

/* ------------------------------------------- the image after the kernel
 *
 * The boot ROM takes only the kernel (src/dsp/kernel.s) on the slow GPIO
 * path. The kernel then receives the rest on SPIB, which listens on RSPI3's
 * clock and data lines with its select tied low inside the SHARC. DSPCS
 * (P3_1) is held high meanwhile, so the FPGA, on the same lines, ignores the
 * stream (tried with 150 000 words of every kind, 2026-12-10). */

#define KERNEL_BYTES 1536               /* 384 words, as the boot ROM takes them */
#define P3_DSPCS    (1u << 1)

int dsp_fast_spbr = 1;                  /* RSPI3's divider: 1 16.7 MHz, 0 33 MHz */

/* word @i of a stream (after the kernel), as the SHARC reads it: the file
 * holds each byte bit-reversed, LSB-first words (sharc_boot.py) */
static uint32_t stream_word(const uint8_t *p, uint32_t i)
{
    uint32_t x = p[4 * i] | p[4 * i + 1] << 8 | p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;

    __asm__("rbit %0, %0\n\trev %0, %0" : "+r"(x));
    return x;
}

/* One 32-bit word out, and all of it gone before this returns. TEND alone
 * is not enough: right after the write it may still say "done" for the
 * word before. So first something received (the word has started), then
 * TEND. What comes back is nothing (SPIB sends zeros) and is dropped.
 * 0 if RSPI3 never finished it. */
static int fast_word(uint32_t w)
{
    uint32_t t0 = ticks();

    SPDR32(RSPI3) = w;
    while (!RX_COUNT(RSPI3))
        if (ticks() - t0 > 10 * TICKS_PER_MS)
            return 0;
    while (!(SPSR(RSPI3) & 0x40))       /* TEND: the word is out */
        if (ticks() - t0 > 10 * TICKS_PER_MS)
            return 0;
    while (RX_COUNT(RSPI3))
        (void)SPDR32(RSPI3);
    return 1;
}

/* wait until P7_6 is @level, at most @ms; 1 if it came */
static int wait_hsk0(int level, uint32_t ms)
{
    uint32_t t0 = ticks();

    while (!!(PPR(7) & HSK0) != level)
        if (ticks() - t0 > ms * TICKS_PER_MS)
            return 0;
    return 1;
}

/* RSPI3 set up for the stream after the kernel, and on, before the SHARC
 * leaves reset: DSPCK is driven, low, from then on. Turned on only after
 * the kernel had sent, its clock line went low after the kernel had turned
 * SPIB on, and SPIB took that edge for a bit: every word came one bit late
 * [HW, 2026-12-11: the same one bit at 8- and 32-bit words, every SPI mode,
 * 2 and 16.7 MHz; gone with RSPI3 on first]. With SPE off, as between
 * commands, RSPI3 seems to leave the line undriven. */
static void rspi3_fast(void)
{
    out_pin(3, P3_DSPCS, 1);            /* the FPGA deselected */
    SPCR(RSPI3) = 0;
    SPBR(RSPI3) = (uint8_t)dsp_fast_spbr;
    SPDCR(RSPI3) = 0x60;                /* 32-bit access */
    SPCKD(RSPI3) = 0;
    SSLND(RSPI3) = 0;
    SPND(RSPI3) = 0;
    SPCMD0(RSPI3) = 0x0301;             /* 32 bits, MSB first, mode 1 (SPIB's CPHASE 1) */
    SPBFCR(RSPI3) = 0xF0;               /* both buffers reset */
    SPBFCR(RSPI3) = 0x30;
    SPCR(RSPI3) = SPCR_SPE | SPCR_MSTR;
}

/* Blocks [destination, count, words...] and zero fills [destination,
 * 0x80000000 + n], @n words at @p, until an end [entry, 0] or @n. P7_6, the
 * SHARC's handshake (kernel.s, load.c), goes low while it deals with a
 * header (or fills zeros) and high when it may have the block's words or
 * the next header; the ARM waits for high after each header. @*sent: the
 * words sent, where it stopped if it did; @*end: 1 if an end was sent. */
static int send_blocks(const uint8_t *p, uint32_t n, uint32_t *sent, int *end)
{
    uint32_t i = 0, k = 0;
    int e = DSP_OK;

    *end = 0;
    while (i + 2 <= n) {
        uint32_t count = stream_word(p, i + 1);

        if (!fast_word(stream_word(p, i)) || !fast_word(count)) {
            e = DSP_SPI_TIMEOUT;
            break;
        }
        i += 2;
        if (count == 0) {               /* the end */
            *end = 1;
            break;
        }
        if (!(count & 0x80000000u) && count > n - i) {
            e = DSP_BAD_IMAGE;
            break;
        }
        delay_us(2);                    /* P7_6 low by then */
        if (!wait_hsk0(1, 100)) {
            e = DSP_BOOT_TIMEOUT;
            break;
        }
        if (count & 0x80000000u)
            continue;
        for (k = 0; k < count; k++)
            if (!fast_word(stream_word(p, i + k))) {
                e = DSP_SPI_TIMEOUT;
                goto stop;
            }
        i += count;
        k = 0;
    }
stop:
    *sent = i + k;
    return e;
}

/* The stream after the kernel (send_blocks), which ends with [entry, 0].
 * @r->bytes counts the bytes sent: where it stopped, if it did. */
static int fast_send(struct dsp_boot_report *r, const struct dsp_image *img,
                     uint16_t *last, uint32_t t0)
{
    uint32_t sent = 0, cpsr;
    int e = DSP_OK, end;

    /* IRQs off: no other task may take RSPI3 while it is set up for this,
     * and no task switch may stretch a wait past its timeout */
    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
    __asm__ volatile("cpsid i" ::: "memory");
    bb_off();                           /* the boot ROM has the kernel */
    /* the kernel: P7_6 low as it starts, high once SPIB is ready for the
     * first header */
    if (!wait_hsk0(0, 20) || (trace(last, r->bytes, 0, t0), !wait_hsk0(1, 20))) {
        e = DSP_BOOT_TIMEOUT;
        goto out;
    }
    trace(last, r->bytes, 0, t0);
    e = send_blocks(img->data + KERNEL_BYTES, (img->size - KERNEL_BYTES) / 4, &sent, &end);
    SPCR(RSPI3) = 0;
    rspi3_command();                    /* DSPCS RSPI3's select again */
out:
    if (!(cpsr & 0x80))
        __asm__ volatile("cpsie i" ::: "memory");
    r->bytes += 4 * sent;
    trace(last, r->bytes, 0, t0);

    return e;
}

int dsp_boot(struct dsp_boot_report *r, const struct dsp_image *img)
{
    uint32_t t0 = ticks(), tw;
    uint16_t last = 0xFFFF;
    int e = DSP_OK, fast_done = 0;

    dsp_trace_n = 0;

    r->bytes = r->waits = 0;
    out_pin(7, DRESD, 0);
    boot_word(1, 1);                    /* the FPGA: SHARC into SPI boot */
    delay_us(1000);
    if (img) {
        rspi3_fast();                   /* before the SHARC runs (above) */
        bb_on(1);                       /* while the SHARC is in reset, as stock's read command */
    } else {
        rspi4_on(1);
        SPBR(RSPI4) = (uint8_t)dsp_boot_spbr;
        SPDR32(RSPI4) = 0x03000000u | SHARC_AT;
        SPCR(RSPI4) = SPCR_SPE | SPCR_MSTR;
        if (!wait_rx(RSPI4, 1)) {
            e = DSP_SPI_TIMEOUT;
            goto out;
        }
    }
    PSR(7) = DRESD << 16 | DRESD;       /* SHARC out of reset */
    delay_us(500);
    while (!img && RX_COUNT(RSPI4))
        (void)SPDR32(RSPI4);

    /* the program, while the SHARC says it is loading (P7_7 high) */
    trace(&last, 0, 0, t0);
    while (PPR(7) & HSK1) {
        trace(&last, r->bytes, 0, t0);
        if (ticks() - t0 > 3000u * TICKS_PER_MS) {
            e = DSP_BOOT_TIMEOUT;
            goto out;
        }
        if (img && !fast_done && r->bytes >= KERNEL_BYTES) {
            fast_done = 1;              /* the rest at once, then wait for P7_7 */
            e = fast_send(r, img, &last, t0);
            if (e != DSP_OK)
                goto out;
            continue;
        }
        if (r->bytes >= SHARC_MAX || fast_done)
            continue;
        if (!(PPR(7) & HSK0)) {         /* the SHARC is busy */
            r->waits++;
            tw = ticks();
            while (!(PPR(7) & HSK0) && (PPR(7) & HSK1) && ticks() - tw < 100 * TICKS_PER_MS)
                trace(&last, r->bytes, 0, t0);
            continue;
        }
        if (img) {                      /* a word: four bytes of the image */
            for (int i = 0; i < 4; i++)
                bb_byte(image_byte(img, r->bytes + i));
        } else {
            SPDR32(RSPI4) = 0xFFFFFFFFu;
            if (!wait_rx(RSPI4, 1)) {
                e = DSP_SPI_TIMEOUT;
                goto out;
            }
            (void)SPDR32(RSPI4);
        }
        r->bytes += 4;
        if (dsp_boot_gap_us)
            delay_us(dsp_boot_gap_us);
    }
out:
    if (img && !fast_done)
        rspi3_command();                /* RSPI3 for commands again */
    if (img)
        bb_off();
    else
        rspi4_off();
    trace(&last, r->bytes, 0, t0);
    boot_word(2, 1);                    /* run */
    tw = ticks();
    while (!(PPR(7) & HSK1) && ticks() - tw < 4000u * TICKS_PER_MS)
        trace(&last, r->bytes, 1, t0);   /* 4 s; the watchdog allows 5 */
    trace(&last, r->bytes, 1, t0);
    if (e == DSP_OK && !(PPR(7) & HSK1))
        e = DSP_NOT_RUNNING;
    if (e == DSP_OK)
        dsp_from_sd = img != 0;
    r->ms = (ticks() - t0) / TICKS_PER_MS;
    return e;
}

/* Reading the SHARC's words, by the stock RSPI3 state machine's rules
 * [FW 0x20118E68, 0x2011913C; DSP.md "Status"]:
 *   - a word is read (FFFFFFFF) only after a poll (80000000), or while a
 *     frame goes on: types 1 (9), 2, 8 and F end a frame;
 *   - P7_6 often stays high after a frame's last word. The stock firmware
 *     then leaves the SHARC alone for 5344 MTU2 ticks (about 160 us).
 *     Reading again sooner stopped the SHARC on the radio [HW, 2026-12-10]:
 *     at once (no words, no audio), or at start-up, with the versions, so
 *     that it ran without a signal and died later;
 *   - no command goes while P7_6 is high. */
unsigned dsp_stale;

int dsp_frame_ends(uint32_t w)
{
    unsigned t = w >> 28;

    return t == 1 || t == 9 || t == 2 || t == 8 || t == 0xF;
}

uint32_t dsp_read(void)
{
    uint32_t w = dsp_word(0xFFFFFFFFu);

    if (dsp_frame_ends(w) && (PPR(7) & HSK0)) {
        dsp_stale++;
        delay_us(160);
    }
    return w;
}

/* The version request E000000k, then a poll; the reply is an F word,
 * usually followed by the filler 10000000 (stock, emulator trace: the
 * reply 0.2 ms after the poll, the next request 2.1 ms later). */
uint32_t dsp_version(int k)
{
    uint32_t v = 0;

    if (!dsp_wait_idle(2000))           /* a word still waits: take it */
        dsp_read();
    dsp_word(0xE0000000u | (uint32_t)k);
    dsp_word(0x80000000u);
    for (int i = 0; i < 4 && dsp_wait_data(300); i++) {
        uint32_t w = dsp_read();

        if (!v && w >> 28 == 0xF)
            v = w;
    }
    delay_us(2000);
    return v;
}

const char *dsp_error(int e)
{
    static const char *const why[] = {
        "ok", "FPGA nSTATUS never high", "FPGA nSTATUS did not follow nCONFIG",
        "FPGA CONF_DONE stayed low", "RSPI transfer timed out",
        "SHARC still loading after 3 s", "SHARC not running (P7_7 low)",
        "SHARC image: a block runs past its end",
    };

    return e >= 0 && e < (int)(sizeof why / sizeof why[0]) ? why[e] : "?";
}

/* ------------------------------------------------ the whole start-up */

/* The first block of words after the run word, as the stock firmware sends
 * it (DSP.md, "RSPI3 words after boot"); the SHARC answers the version
 * requests only after these. */
static const uint32_t startup_words[] = {
    0x00000000, 0x01000200, 0x020000A0, 0x11000000, 0x13000000, 0x20000000,
    0x22000000, 0x2300FF00, 0x24000000, 0x25000000, 0x27000000, 0x4007BDEF,
    0x41000000, 0x42000000, 0x43000000, 0x44000000, 0x45000000, 0x46000000,
    0x50000000, 0x51000000, 0x52000000, 0x57000000, 0x58000000, 0x59000000,
    0x61000000, 0x62000000, 0x71000000,
};

struct dsp_status dsp_status;

static void show(int i, int state, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vformat(dsp_status.line[i], sizeof dsp_status.line[i], fmt, ap);
    va_end(ap);
    dsp_status.state[i] = state;
    dsp_status.seq++;
    if (state == DSP_GOOD)              /* results into the log too */
        LOGI("%s", dsp_status.line[i]);
    else if (state == DSP_BAD)
        LOGE("%s", dsp_status.line[i]);
}

/* A version word back into its four tag characters: F, the 4th character
 * as a digit, then the first three (F0333036 -> "3060") */
static void tag_half(uint32_t v, char *out)
{
    out[0] = (char)(v >> 16);
    out[1] = (char)(v >> 8);
    out[2] = (char)v;
    out[3] = (char)('0' + (v >> 24 & 0xF));
}

/* Every step of DSP_BOOT.md in order, each result into dsp_status for the
 * screen (a debugging aid, not a product screen). An image given that does
 * not work is tried again from the flash. */
int dsp_start(const struct dsp_image *fpga, const struct dsp_image *prog)
{
    static const uint8_t rdid = 0x9F;
    struct dsp_boot_report r;
    uint8_t id[3];
    uint32_t n, t0, v[6];
    char tags[3][9];
    int e;

    for (int i = 0; i < DSP_LINES; i++)
        show(i, DSP_WAITING, "");
    dsp_pins();

    show(0, DSP_BUSY, "Flash  ...");
    e = dsp_flash(&rdid, 1, id, 3);
    show(0, e == DSP_OK && id[0] == 0x9D ? DSP_GOOD : DSP_BAD,
         "Flash  ID %02x %02x %02x%s", id[0], id[1], id[2],
         id[0] == 0x9D && id[1] == 0x60 && id[2] == 0x15 ? "  IS25LP016D" : "");

    show(1, DSP_BUSY, "FPGA   configuring%s ...", fpga ? " from SD" : "");
    t0 = ticks();
    e = dsp_fpga_config(&n, fpga);
    if (e != DSP_OK && fpga) {
        LOGW("FPGA from SD: %s, %lu bytes; from the flash", dsp_error(e), (unsigned long)n);
        show(1, DSP_BUSY, "FPGA   from SD: %s; flash ...", dsp_error(e));
        fpga = 0;
        t0 = ticks();
        e = dsp_fpga_config(&n, 0);
    }
    show(1, e == DSP_OK ? DSP_GOOD : DSP_BAD, "FPGA   %s, %s, %lu bytes, %lu ms", dsp_error(e),
         fpga ? "SD" : "flash", (unsigned long)n, (unsigned long)((ticks() - t0) / TICKS_PER_MS));
    if (e != DSP_OK)
        return e;

    show(2, DSP_BUSY, "SHARC  loading%s ...", prog ? " from SD" : "");
    e = dsp_boot(&r, prog);
    if (e != DSP_OK && prog) {
        /* why, into the log: the retry below overwrites the trace */
        LOGW("SHARC from SD: %s, %lu bytes, %lu waits, %lu ms; from the flash", dsp_error(e),
                   (unsigned long)r.bytes, (unsigned long)r.waits, (unsigned long)r.ms);
        for (int i = 0; i < dsp_trace_n; i++)
            LOGW("  %7lu us %7lu bytes %s reset %d P7_6 %d P7_7 %d",
                       (unsigned long)dsp_trace[i].us, (unsigned long)dsp_trace[i].bytes,
                       dsp_trace[i].pins & 16 ? "run " : "load", dsp_trace[i].pins & 1,
                       dsp_trace[i].pins >> 1 & 1, dsp_trace[i].pins >> 2 & 1);
        show(2, DSP_BUSY, "SHARC  from SD: %s; flash ...", dsp_error(e));
        prog = 0;
        e = dsp_boot(&r, 0);
    }
    show(2, e == DSP_OK ? DSP_GOOD : DSP_BAD, "SHARC  %s, %s, %lu bytes, %lu ms",
         e == DSP_OK ? "running" : dsp_error(e), prog ? "SD" : "flash", (unsigned long)r.bytes,
         (unsigned long)r.ms);
    if (e != DSP_OK)
        return e;

    show(3, DSP_BUSY, "Tags   ...");
    for (unsigned i = 0; i < sizeof startup_words / sizeof startup_words[0]; i++)
        dsp_word(startup_words[i]);
    {
        static const int order[] = { 2, 3, 0, 1, 4, 5 };    /* as stock asks */

        for (int i = 0; i < 6; i++)
            dsp_status.ver[order[i]] = v[order[i]] = dsp_version(order[i]);
    }
    for (int t = 0; t < 3; t++) {
        tag_half(v[2 * t], tags[t]);
        tag_half(v[2 * t + 1], tags[t] + 4);
        tags[t][8] = 0;
    }
    /* only for the record: the SHARC already said it runs (P7_7), and a
     * reply missed now and then must not stop the receiver */
    if ((v[0] >> 28) != 0xF || (v[2] >> 28) != 0xF)
        LOGW("version replies incomplete: %08lx %08lx %08lx %08lx %08lx %08lx",
             (unsigned long)v[0], (unsigned long)v[1], (unsigned long)v[2],
             (unsigned long)v[3], (unsigned long)v[4], (unsigned long)v[5]);
    show(3, DSP_GOOD, "Tags   FPGA %s  DSP %s/%s", tags[1], tags[0], tags[2]);
    return DSP_OK;
}

/* The SHARC again, with another program (0: the flash's): the FPGA
 * keeps running. Then the
 * startup words and the version requests, as dsp_start; the receiver's
 * words are radio_restart()'s. An image that does not boot: the flash's. */
int dsp_reload(const struct dsp_image *prog)
{
    struct dsp_boot_report r;
    int e;

    e = dsp_boot(&r, prog);
    if (e != DSP_OK && prog) {
        LOGW("SHARC reload: %s, %lu bytes; from the flash", dsp_error(e), (unsigned long)r.bytes);
        e = dsp_boot(&r, 0);
    }
    if (e != DSP_OK) {
        LOGE("SHARC reload: %s", dsp_error(e));
        return e;
    }
    LOGI("SHARC reloaded, %lu bytes, %lu ms", (unsigned long)r.bytes, (unsigned long)r.ms);
    for (unsigned i = 0; i < sizeof startup_words / sizeof startup_words[0]; i++)
        dsp_word(startup_words[i]);
    {
        static const int order[] = { 2, 3, 0, 1, 4, 5 };    /* as stock asks */

        for (int i = 0; i < 6; i++)
            dsp_status.ver[order[i]] = dsp_version(order[i]);
    }
    return DSP_OK;
}
