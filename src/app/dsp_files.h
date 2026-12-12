/* The DSP's files from the SD card (dsp_files.c): \IC-705\FPGA.BIN, the
 * FPGA's bitstream, as it is in the image flash after its 8-byte tag
 * (tools/dsp_split.py cuts it from a flash dump); \IC-705\DSPPROG.BIN, a
 * whole SHARC program behind its boot kernel: ours (src/dsp,
 * tools/sharc/build_dsp.py), or stock's. A file that is not there: from
 * the flash. */
#ifndef DSP_FILES_H
#define DSP_FILES_H

#include "dsp.h"

void dsp_files_load(void);              /* remote task, card open */
/* dsp task: waits (at most @ms) until dsp_files_load() is done, then the
 * files it found, 0 for one it did not */
void dsp_files_wait(uint32_t ms, const struct dsp_image **fpga, const struct dsp_image **prog);

#endif
