/* Remote access over the USB serial port: the command line, file and RAM
 * transfers, screenshots, memory and registers, restarting BOOT.BIN. Used
 * by BOOT.BIN (remote mode) and by programs that want to be updated while
 * they run (a FreeRTOS task, src/rtos/remote_task.c).
 *
 *   remote_init(&config);   once, after usb_init()
 *   remote_poll();          often: every millisecond, more while
 *                           remote_busy() says a transfer is under way
 *
 * Nothing here is thread-safe: one task (or the main loop) calls it all,
 * and owns USB and the SD card. */
#ifndef REMOTE_H
#define REMOTE_H

#include <stdint.h>
#include "board.h"

#define PROMPT "ic705> "

/* A command: @argc arguments in @argv, the command's name not among them,
 * at least as many as min_args. Returns CMD_OK, or CMD_USAGE for the
 * console to show how it is used. */
enum { CMD_OK, CMD_USAGE };

struct remote_command {
    const char *name;
    const char *args;                   /* how they are written, for help */
    int min_args;
    const char *what;
    int (*run)(int argc, char **argv);
};

enum remote_event {
    REMOTE_PROGRESS,                    /* a file is arriving */
    REMOTE_DONE,                        /* a file was written */
    REMOTE_ERROR,                       /* something went wrong */
};

struct remote_config {
    const char *banner;                 /* "IC-705 SD boot 0.5", on connecting and in info */
    const struct remote_command *commands;     /* the program's own, after the common ones */
    int n_commands;
    void (*event)(enum remote_event e, const char *text);  /* may be 0 */
    void (*usb_changed)(void);          /* the USB state changed; may be 0 */
    void (*info)(void);                 /* more lines for "info"; may be 0 */
    void (*leaving)(void);              /* before "boot" starts BOOT.BIN; may be 0 */
};

void remote_init(const struct remote_config *config);
void remote_poll(void);
int remote_busy(void);                  /* a transfer under way: poll again soon */
unsigned remote_lines(void);            /* command lines run so far */

/* output to the port, while it is open */
int remote_send(const void *p, int n);  /* raw bytes; how many were taken */
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));    /* "error: ..." */

/* for commands */
uint32_t parse_number(const char *s, int base, int *ok);   /* *ok = 0 if not one */
int same_text(const char *a, const char *b);                /* case ignored */

/* card.c: \IC-705 on the SD card */
extern uint32_t ic705_dir;              /* its first cluster; 0: not open */
extern char card_info[40];              /* "SDHC, FAT32", or what is wrong */
extern int card_result;                 /* card_open: 1 not tried, 0 open, else an E_ code */
int card_open(void);

struct header {                         /* tools/mkboot.py */
    char magic[8];
    uint32_t version, load, size, entry, image_crc, header_crc;
};
/* what is wrong with @file (@size bytes, header first) as a program that must
 * end below @limit; 0 if nothing */
const char *check_header(const uint8_t *file, uint32_t size, uint32_t limit);
/* \IC-705\@name into @dest (@room bytes), checked; its header, or 0 */
const struct header *load_file(const char *name, uint8_t *dest, uint32_t room, uint32_t limit);

/* restart.c */
#define REMOTE_STAY       REG32(RAM_TRAMP + 0x100)   /* set: BOOT.BIN stays in remote mode */
#define REMOTE_STAY_MAGIC 0x59415453u                /* "STAY" */
#define REMOTE_WHY        ((char *)(RAM_TRAMP + 0x104))  /* why, if APP.BIN stopped */
#define REMOTE_WHY_SIZE   64
void remote_leave_usb(void);            /* USB off once the host has read what was said */
/* BOOT.BIN again, in remote mode, @why (0: none) for its screen; returns
 * only if it cannot */
void start_boot(const char *why);

/* the common commands, for programs that make their own table */
int cmd_put(int argc, char **argv);
int cmd_load(int argc, char **argv);
int cmd_shot(int argc, char **argv);
int cmd_md(int argc, char **argv);
int cmd_mw(int argc, char **argv);
int cmd_go(int argc, char **argv);
int cmd_dsp(int argc, char **argv);
int cmd_fm(int argc, char **argv);
int cmd_tx(int argc, char **argv);
int cmd_bt(int argc, char **argv);
int cmd_gps(int argc, char **argv);
int cmd_scope(int argc, char **argv);

/* transfer.c, for console.c */
int transfer_busy(void);
void transfer_poll(void);               /* prints the prompt when done */
void transfer_cancel(void);
void remote_event(enum remote_event e, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#endif
