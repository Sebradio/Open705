/* The DSP's files from the SD card (dsp_files.h). The remote task owns
 * the card, so it reads them, once, as soon as the card is open; the dsp
 * task waits for that before it starts the DSP. */
#define LOG_TAG "dsp"
#include "FreeRTOS.h"
#include "task.h"
#include "dsp_files.h"
#include "errors.h"
#include "fat.h"
#include "log.h"
#include "remote.h"

#define FPGA_FILE  "FPGA.BIN"
#define PROG_FILE  "DSPPROG.BIN"
#define OURS_FILE  "FPGATEST.BIN"       /* our FPGA design: started with if there */
#define FPGA_ROOM  (512 * 1024)         /* the flash keeps 0x80000 for it */
#define PROG_ROOM  (256 * 1024)         /* and 0x40000 for the program */

static uint8_t fpga_data[FPGA_ROOM] __attribute__((aligned(4)));
static uint8_t prog_data[PROG_ROOM] __attribute__((aligned(4)));
static uint8_t ours_data[FPGA_ROOM] __attribute__((aligned(4)));
static struct dsp_image fpga = { fpga_data, 0 }, prog = { prog_data, 0 };
static struct dsp_image ours = { ours_data, 0 };
static volatile int done;               /* dsp_files_load() has run */

/* \IC-705\@name into @img's buffer (@room bytes); its size, 0 if none */
static void load(const char *name, struct dsp_image *img, uint32_t room)
{
    uint32_t cluster, size;
    int r;

    img->size = 0;
    if ((r = fat_find_in(ic705_dir, name, 0, &cluster, &size))) {
        if (r != E_NOFILE)
            LOGW("%s: %s", name, error_name(r));
        return;
    }
    if (size > room) {
        LOGW("%s: %lu bytes, room for %lu", name, (unsigned long)size,
                   (unsigned long)room);
        return;
    }
    if ((r = fat_load(cluster, size, (uint8_t *)img->data, room))) {
        LOGW("%s: %s", name, error_name(r));
        return;
    }
    img->size = size;
    LOGI("%s on the card, %lu bytes", name, (unsigned long)size);
}

void dsp_files_load(void)
{
    if (ic705_dir || !card_open()) {
        load(FPGA_FILE, &fpga, FPGA_ROOM);
        load(PROG_FILE, &prog, PROG_ROOM);
        load(OURS_FILE, &ours, FPGA_ROOM);
    }
    __asm__ volatile("" ::: "memory");  /* the files in place before the flag */
    done = 1;
}

void dsp_files_wait(uint32_t ms, const struct dsp_image **f, const struct dsp_image **p)
{
    for (uint32_t t = 0; !done && t < ms; t += 10)
        vTaskDelay(pdMS_TO_TICKS(10));
    *f = done && fpga.size ? &fpga : 0;
    *p = done && prog.size ? &prog : 0;
}

const struct dsp_image *dsp_files_ours(void)
{
    return done && ours.size ? &ours : 0;
}

const struct dsp_image *dsp_files_fpga(const char *name)
{
    if (!ic705_dir && card_open())
        return 0;
    load(name, &fpga, FPGA_ROOM);
    return fpga.size ? &fpga : 0;
}
