/* Our own FPGA designs on trial (docs/fpga/PLAN.md), by hand from the
 * command line ("fpga", remote/dsp_cmd.c): stock's FPGA and SHARC stop,
 * our image is configured from RAM, the ARM reads what it reports, and
 * then stock's FPGA comes back from the image flash. */
#ifndef FPGA_TEST_H
#define FPGA_TEST_H

#include <stdint.h>
#include "dsp.h"

/* The SHARC held in reset, @img configured; DSP_OK or why not. @bytes:
 * how many went out. The pins are then set for fpga_test_read(). */
int fpga_test_config(const struct dsp_image *img, uint32_t *bytes);

/* One read-out of rtl/listen.sv's kind: DSPCS low, a DSPCK pulse with
 * DSPR high (the FPGA loads its counts), then @n words, LSB first, a bit
 * from FRM (P2_9) before each pulse. @at: the tick of the load. */
void fpga_test_read(uint32_t *w, int n, uint32_t *at);

/* FRM (P2_9) watched for @ms ms by polling with interrupts off, for
 * rtl/clocks.sv: @edges
 * rising edges after the first, @dt the ticks from the first to the last.
 * The rate is @edges * TICKS_PER_SEC / @dt. */
void fpga_test_frm(uint32_t ms, uint32_t *edges, uint32_t *dt);

/* Stock's FPGA again, from the image flash, then the SHARC with @prog (0:
 * the flash's), as dsp_reload does. DSP_OK or why not. */
int fpga_test_stock(const struct dsp_image *prog);

#endif
