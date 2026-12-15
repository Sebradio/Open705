/* Our own FPGA designs on trial (fpga_test.h).
 *
 * The read-out uses lines that run from the ARM into the FPGA anyway, so
 * the FPGA drives nothing new to answer but FRM (fpga/rtl/listen.sv):
 *   P3_0  DSPCK  out, GPIO   the clock: the FPGA acts on its rising edge
 *   P3_1  DSPCS  out, GPIO   low while reading: FRM is 0 otherwise
 *   P3_2  DSPR   out, GPIO   high at a clock: load the counts; low: shift
 *   P2_9  FRM    in          the bit (read in any pin mode: PPR)
 * Each word comes LSB first. The three P3 lines also reach the SHARC's SPI
 * port, so the SHARC is held in reset meanwhile. dsp_pins() puts P3 back
 * to RSPI3. */
#define LOG_TAG "fpga"
#include "board.h"
#include "fpga_test.h"
#include "log.h"
#include "pins.h"

#define P3_DSPCK    (1u << 0)
#define P3_DSPCS    (1u << 1)
#define P3_DSPR     (1u << 2)
#define P2_FRM      (1u << 9)
#define P7_DRESD    (1u << 5)           /* the SHARC's reset, low = reset */
#define HALF_BIT_US 2                   /* the read-out's pace: 4 us a bit */

static void wait_us(uint32_t us)
{
    uint32_t t0 = ticks();

    while (ticks() - t0 < us * (TICKS_PER_MS / 1000))
        ;
}

static void out_gpio(int port, uint16_t bit, int level)
{
    PSR(port) = (uint32_t)bit << 16 | (level ? bit : 0);
    pins_gpio(port, bit);
    pins_output(port, bit, level);
}

int fpga_test_config(const struct dsp_image *img, uint32_t *bytes)
{
    int e;

    dsp_pins();                         /* the SHARC into reset, among others */
    out_gpio(7, P7_DRESD, 0);
    e = dsp_fpga_config(bytes, img);
    out_gpio(3, P3_DSPCS, 1);           /* not selected */
    out_gpio(3, P3_DSPCK, 0);
    out_gpio(3, P3_DSPR, 0);
    return e;
}

/* one DSPCK pulse: the FPGA acts on its rising edge */
static void clock(void)
{
    PSR(3) = (uint32_t)P3_DSPCK << 16 | P3_DSPCK;
    wait_us(HALF_BIT_US);
    PSR(3) = (uint32_t)P3_DSPCK << 16;
    wait_us(HALF_BIT_US);
}

void fpga_test_read(uint32_t *w, int n, uint32_t *at)
{
    PSR(3) = (uint32_t)(P3_DSPCS | P3_DSPR) << 16 | P3_DSPR;   /* selected, load */
    wait_us(HALF_BIT_US);
    *at = ticks();
    clock();                            /* the counts into the shift register */
    PSR(3) = (uint32_t)P3_DSPR << 16;   /* from now on: shift */
    for (int i = 0; i < n; i++) {
        uint32_t v = 0;

        for (int b = 0; b < 32; b++) {  /* LSB first */
            v |= (uint32_t)!!(PPR(2) & P2_FRM) << b;
            clock();
        }
        w[i] = v;
    }
    PSR(3) = (uint32_t)P3_DSPCS << 16 | P3_DSPCS;
}

/* At 48 kHz each level of FRM lasts 10 us: a loop of a few reads cannot
 * miss one, but a task switch can, so interrupts are off meanwhile (hence
 * the short window). Timing from edge to edge, not over the window, leaves
 * only the tick's 1/6 us as error. */
void fpga_test_frm(uint32_t ms, uint32_t *edges, uint32_t *dt)
{
    uint32_t c = pins_irq_off();
    uint32_t t0 = ticks(), first = 0, last = 0, n = 0;
    int was = !!(PPR(2) & P2_FRM);

    while (ticks() - t0 < ms * TICKS_PER_MS) {
        int now = !!(PPR(2) & P2_FRM);

        if (now && !was) {
            last = ticks();
            if (n++ == 0)
                first = last;
        }
        was = now;
    }
    pins_irq_restore(c);
    *edges = n ? n - 1 : 0;
    *dt = last - first;
}

int fpga_test_stock(const struct dsp_image *prog)
{
    uint32_t n;
    int e;

    dsp_pins();                         /* P3 back to RSPI3, the SHARC in reset */
    e = dsp_fpga_config(&n, 0);
    if (e != DSP_OK) {
        LOGE("stock's FPGA from the flash: %s", dsp_error(e));
        return e;
    }
    return dsp_reload(prog);
}
