/* The Bluetooth module (IC1131, Hosiden HRM1016 [SM p87]): its power, its
 * UART and stock's step sequencer, which starts it, connects the headset
 * paired with it and opens the audio link while audio is wanted there.
 *
 * Wiring [SM p87; stock FW]:
 *   P4_10  BTPWS     out  high: the module's supply (BT3R3V) on
 *   P4_11  BTRST     out  low: held in reset (its RST# and VREGENABLE)
 *   P7_1   BT_TXD    SCIF4 TxD -> its UART_RX
 *   P7_2   BT_RXD    SCIF4 RxD <- its UART_TX
 *   P5_6   BTPTT     in   <- PIO[6] (stock reads it; the user's headset
 *                         sends its PTT as frames 1E instead)
 *   P5_7   CPU_DEMP  out  -> PIO[4], data-channel flow control: high
 *   P5_8   BT_DEMP   in   <- PIO[3], the same the other way (not used)
 *   sub-CPU register 2 (radio_sub2_bt, sent by radio_sub2_send()):
 *          bit 4 BTHOP -> PIO[2], high while on; going low, the module
 *          answers "00 00" and switches itself off
 *          bit 3 BT_TEST -> PIO[13], low
 *   BT_AF / BT_MOD: the radio's audio to it / the headset's audio from it.
 *
 * The UART [stock FW]: SCIF4, 8N1, BRR 25 with SMR 0 (P1 / 832: about
 * 77 kbaud). Frames are CI-V like:
 *   FE F1 cmd data... FD
 * F1 addresses the module (and its answers); data bytes FA..FF go as FF,
 * byte & 0x0F. Other addresses carry CI-V frames of a paired data device
 * (not handled here).
 *
 * Found on the radio with the user's BT PTT headset (paired under stock,
 * class 24 04 04):
 *  - The headset's PTT button comes as "1E addr 00" (pressed) and
 *    "1E addr 01" (released); its volume keys as "21 addr level".
 *  - The audio link: "1A addr" opens it, answered 1A 00 00 addr (1A 01 02:
 *    busy, then the 00 00 follows); 1B closes it; 1F / 20 come unasked.
 *    While it is up, radio.c sends the SHARC the headset as the transmit
 *    audio's source and the receive audio to the headset.
 *  - Left powered across a restart of our program, the module stays
 *    silent after a short power-off, and starts after 10 s off.
 *  - It switched itself off now and then while anything else wrote
 *    register 2 (the backlight wrote 0x04 there, BTHOP low). If it does
 *    again, the log shows the last frames sent to the sub-CPU.
 *
 * bt_start() may be called at any time: it powers the module off and on,
 * a reconnect on demand; bt_init() starts the BT task first. Everything
 * the module sends is logged. */

#define LOG_TAG "bt"
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "bt.h"
#include "irq.h"
#include "lib.h"
#include "log.h"
#include "pins.h"
#include "radio.h"
#include "sublink.h"

#define STBCR4      REG8(0xFCFE0424)        /* bit 3: SCIF4 */
#define SCIF4       0xE8009000
#define SCSMR       REG16(SCIF4 + 0x00)
#define SCBRR       REG8(SCIF4 + 0x04)
#define SCSCR       REG16(SCIF4 + 0x08)
#define SCFTDR      REG8(SCIF4 + 0x0C)
#define SCFSR       REG16(SCIF4 + 0x10)
#define SCFRDR      REG8(SCIF4 + 0x14)
#define SCFCR       REG16(SCIF4 + 0x18)
#define SCFDR       REG16(SCIF4 + 0x1C)     /* 12:8 bytes to send, 4:0 received */
#define SCSPTR      REG16(SCIF4 + 0x20)
#define SCLSR       REG16(SCIF4 + 0x24)     /* bit 0: overrun */
#define SCSCR_TE    0x20
#define SCSCR_RE    0x10
#define SCSCR_RIE   0x40
#define SCSCR_REIE  0x08
/* SCIF4's interrupts: BRI 237, ERI 238, RXI 239 (TXI 240 not used) */
#define SCIF4_IRQ0  237
#define SCIF4_NIRQ  3

#define BTPWS       (1u << 10)              /* P4 */
#define BTRST       (1u << 11)
#define BT_TXD      (1u << 1)               /* P7 */
#define BT_RXD      (1u << 2)
#define BTPTT       (1u << 6)               /* P5 */
#define CPU_DEMP    (1u << 7)               /* P5, out: high as stock keeps it (data flow control) */

volatile uint8_t radio_sub2_bt;             /* radio.c ORs this into sub register 2 */
volatile uint8_t radio_sub2_sent = 0xFF;    /* unknown until radio.c writes it */
struct bt_state bt = { .link_auto = 1 };

/* ------------------------------------------------------------ the UART */

static uint8_t rx_ring[512];
static volatile unsigned rx_in, rx_out;

static void scif4_irq(void)
{
    bt.rx_irqs++;                           /* diagnostics ("bt st") */
    while (SCFDR & 0x1F) {
        uint8_t c = SCFRDR;
        unsigned n = (rx_in + 1) % sizeof rx_ring;

        bt.rx_bytes++;
        if (n != rx_out) {
            rx_ring[rx_in] = c;
            rx_in = n;
        }
    }
    if (SCLSR & 1) {
        SCLSR = 0;
        bt.overruns++;
    }
    SCFSR = SCFSR & ~0x0093u;               /* ER, BRK, RDF, DR cleared */
    (void)SCFSR;
}

static void uart_on(void)
{
    STBCR4 &= ~0x08;                        /* SCIF4's clock */
    (void)STBCR4;
    SCSCR = 0;
    SCFCR = 6;                              /* both FIFOs reset */
    SCFSR = 0;
    SCLSR = 0;
    SCSMR = 0;                              /* asynchronous, 8N1, P1 */
    SCBRR = 25;
    SCSPTR |= 3;
    SCFCR = 0x30;                           /* receive trigger 1 byte */
    pins_function(7, BT_TXD | BT_RXD, 4);
    rx_in = rx_out = 0;
    for (unsigned i = 0; i < SCIF4_NIRQ; i++)
        irq_attach(SCIF4_IRQ0 + i, scif4_irq, IRQ_PRIO_DEFAULT, IRQ_LEVEL);
    SCSCR = SCSCR_TE | SCSCR_RE | SCSCR_RIE | SCSCR_REIE;
}

static void uart_off(void)
{
    SCSCR = 0;
    for (unsigned i = 0; i < SCIF4_NIRQ; i++)
        irq_detach(SCIF4_IRQ0 + i);
    pins_gpio(7, BT_TXD | BT_RXD);
    pins_input(7, BT_TXD | BT_RXD);
}

static void put_byte(uint8_t c)
{
    uint32_t t0 = ticks();

    while ((SCFDR >> 8 & 0x1F) >= 16)
        if (ticks() - t0 > 10 * TICKS_PER_MS)
            return;
    SCFTDR = c;
}

/* A frame to the module: FE F1 @cmd @data FD, data escaped */
void bt_send(uint8_t cmd, const uint8_t *data, int n)
{
    char hex[3 * 24 + 1];
    int k = 0;

    if (!bt.on)                             /* off: its UART too */
        return;
    put_byte(0xFE);
    put_byte(0xF1);
    put_byte(cmd);
    for (int i = 0; i < n; i++) {
        if (data[i] >= 0xFA) {
            put_byte(0xFF);
            put_byte(data[i] & 0x0F);
        } else {
            put_byte(data[i]);
        }
        if (k < (int)sizeof hex - 4)
            k += format(hex + k, (int)sizeof hex - k, " %02x", data[i]);
    }
    put_byte(0xFD);
    hex[k] = 0;
    if (bt.log_frames)
        LOGI("BT > %02x%s", cmd, hex);
}

/* ------------------------------------------------------------ frames in */

static uint8_t frame[80];
static int frame_n = -1;                    /* -1: outside a frame */
static int escaped;

/* the next whole frame into frame[0..n): address, command, data; 0 if none */
static int next_frame(void)
{
    while (rx_out != rx_in) {
        uint8_t c = rx_ring[rx_out];

        rx_out = (rx_out + 1) % sizeof rx_ring;
        if (c == 0xFE) {                    /* a frame (re)starts */
            frame_n = 0;
            escaped = 0;
        } else if (frame_n < 0) {
            bt.stray++;
        } else if (c == 0xFD) {
            int n = frame_n;

            frame_n = -1;
            if (n >= 2)
                return n;
        } else if (c == 0xFF && !escaped) {
            escaped = 1;
        } else if (frame_n < (int)sizeof frame) {
            frame[frame_n++] = escaped ? (uint8_t)(0xF0 | c) : c;
            escaped = 0;
        }
    }
    return 0;
}

static void log_frame(int n)
{
    char hex[3 * 40 + 1];
    int k = 0;

    if (!bt.log_frames)                     /* off by default: one every second */
        return;
    for (int i = 2; i < n && k < (int)sizeof hex - 4; i++)
        k += format(hex + k, (int)sizeof hex - k, " %02x", frame[i]);
    hex[k] = 0;
    LOGI("BT < %02x %02x%s", frame[0], frame[1], hex);
}

/* ------------------------------------------------------------ the BT task */

/* The module is driven by a task of its own, bt_task(), written in the
 * order things happen: power it, wait for its start message, ask it what
 * it has, then stay idle, connecting the headset and opening or closing
 * the audio link. Waiting (wait_frame(), wait_ms()) lets the other tasks
 * run; the frames that come meanwhile are read and handled (handle()).
 *
 * It follows stock's step sequencer [stock FW: the step number at
 * 0x2038006f, its table 0x202d8d2c, run from 0x20013ba8; decoded with
 * re/bt_sm.py]; stock's step numbers are in the comments. Left out:
 * stock's steps for pairing, the data device and the menu's requests,
 * and its step 13, which writes the
 * module's name when it has none (ours has).
 *
 * bt_start() and bt_stop() only ask (asked); the task does it. Any wait
 * ends early when something was asked, or when the module switched itself
 * off; the task then powers it off and does what was asked. */

/* Connecting the headset (ours; stock tries 3 times at most, only with
 * its auto-connect setting on): for as long as it is not connected, a
 * connect CONNECT_GAP_MS after the last one's answer: a headset may come
 * and go at any time. A connect that fails is answered 07 01 20 after
 * 5.1 s (the page time-out). The first LOST_WAIT_MS after a link was
 * lost: a connect sent 5 ms after "17" was never answered [HW,
 * 2026-12-12]. CONNECT_ANSWER_MS without any answer: logged (the
 * receive side's state with it), and the connects go on. */
#define CONNECT_GAP_MS  1000
#define LOST_WAIT_MS    2000
#define CONNECT_ANSWER_MS 8000
#define AUDIO_GAP_MS    5000                /* a 1A again after one failed (ours) */

static volatile int asked = -1;             /* bt_start: 1, bt_stop: 0; -1 nothing */
static int quit;                            /* end the waits: something was asked */
static int stopping;                        /* we sent 00: its answer 00 is no surprise */
static uint8_t frames[32];                  /* commands received, not yet waited for: a bit each */
static int list_done;                       /* the last paired entry (0C) came */
static int conn_tries;                      /* connects since start-up or the last link */
static uint32_t conn_t0;                    /* the last connect sent, or the link lost */
static int conn_lost;                       /* the link was lost (not a start-up) */
static uint32_t audio_t0;                   /* the last 1A sent */

/* a frame asked for from another task (the console), sent by the BT task */
static uint8_t req[40];
static volatile int req_n;                  /* bytes in req: command, data */

static void bt_task(void *arg);

int bt_request(const uint8_t *cmd_data, int n)
{
    if (req_n || n < 1 || n > (int)sizeof req)
        return -1;
    memcpy(req, cmd_data, (unsigned)n);
    req_n = n;
    return 0;
}

static int task_started;

/* the BT task, once (APP.BIN; BOOT.BIN has no tasks and only links
 * bt_start/bt_stop for its console) */
void bt_init(void)
{
    if (!task_started) {
        task_started = 1;
        xTaskCreate(bt_task, "bt", 1024, 0, 1, 0);
    }
}

/* on (again: off first, so it reconnects) */
void bt_start(void)
{
    asked = 1;
}

void bt_stop(void)
{
    asked = 0;
}

/* For the radio's power-off: the module told (00) and powered off, as
 * stock's steps 17 and 18 do, @ms at most. From a task, the scheduler
 * running (the BT task does it). */
void bt_off_wait(uint32_t ms)
{
    if (!task_started)
        return;
    asked = 0;
    for (uint32_t t0 = ticks(); (bt.on || asked != -1) && ticks() - t0 < ms * TICKS_PER_MS;)
        vTaskDelay(pdMS_TO_TICKS(10));
}

/* ---- frames from the module */

static void forget_links(void)
{
    memset(&bt.link, 0, sizeof bt.link);
    memset(frames, 0, sizeof frames);
    bt.ptt = 0;
    bt.connected = 0;
    bt.audio = 0;
    bt.booted = 0;
    bt.paired = 0;
    list_done = 0;
}

/* the frame just read: what it tells about the headset; its command is
 * kept for wait_frame() */
static void handle(int n)
{
    uint8_t cmd = frame[1];

    log_frame(n);
    if (frame[0] != 0xF1) {
        bt.other++;
        return;
    }
    switch (cmd) {
    case 0x00:                              /* it switched itself off */
        if (!stopping && bt.booted) {       /* unasked: stock has no rule for that */
            LOGW("BT: the module switched itself off (sub-CPU register 2 %02x); on again",
                 radio_sub2_sent);
            sublink_recent();
            bt.restarts++;
            asked = 1;
        }
        break;
    case 0x15:                              /* it has started */
        bt.booted = 1;
        break;
    case 0x0C:                              /* one paired entry: n, i, ?, address, class, .., name */
        if (n >= 2 + 9 && bt.paired < 8) {
            if (bt.paired == 0)
                memcpy(bt.addr, frame + 2 + 3, 6);
            bt.paired++;
            if (frame[3] >= frame[2])       /* the last of them [inferred] */
                list_done = 1;
        }
        break;
    case 0x07:                              /* our connect: 00 00 addr .. connected */
        if (n >= 4 && frame[2] == 0) {
            bt.connected = 1;
            conn_tries = 0;
        }
        break;
    case 0x08:                              /* our disconnect: 08 00 addr done */
        if (n >= 3 && frame[2] == 0) {
            bt.connected = 0;
            bt.audio = 0;
            bt.ptt = 0;
        }
        break;
    case 0x1A:                              /* the audio link opened (1A 00 ..; 1A 01 02 busy) */
        if (n >= 3 && frame[2] == 0)
            bt.audio = 1;
        break;
    case 0x1F:                              /* opened unasked */
        bt.audio = 1;
        break;
    case 0x1B:                              /* closed */
    case 0x20:
        bt.audio = 0;
        break;
    case 0x1E:                              /* the headset's PTT button: addr, 0 pressed, 1 released */
        bt.connected = 1;
        if (n >= 2 + 7)
            bt.ptt = frame[2 + 6] == 0;
        break;
    case 0x21:                              /* the headset's volume keys: addr, level */
        if (n >= 2 + 7)
            bt.volume = frame[2 + 6];
        break;
    case 0x16:                              /* a device connected (16 addr 00) or not */
    case 0x17:                              /* the link lost [inferred] */
        bt.link_events++;
        bt.ptt = 0;
        bt.connected = cmd == 0x16 && frame[n - 1] == 0;
        if (!bt.connected)
            bt.audio = 0;
        conn_tries = 0;                     /* lost: connects again, */
        conn_t0 = ticks();                  /* the first LOST_WAIT_MS from now */
        conn_lost = 1;
        if (n - 2 <= (int)sizeof bt.link) {
            memcpy(bt.link, frame + 2, (unsigned)(n - 2));
            bt.link_n = n - 2;
        }
        break;
    default:
        break;
    }
    frames[cmd >> 3] |= (uint8_t)(1u << (cmd & 7));
}

/* ---- waiting */

/* what came meanwhile: frames handled, the console's frame sent, a request
 * noticed (quit) */
static void pump(void)
{
    int n;

    while ((n = next_frame()) > 0)
        handle(n);
    if (req_n) {
        bt_send(req[0], req + 1, req_n - 1);
        req_n = 0;
    }
    if (asked != -1)
        quit = 1;
}

/* a frame with command @cmd came since the last look (taken) */
static int got(uint8_t cmd)
{
    uint8_t m = (uint8_t)(1u << (cmd & 7));

    if (!(frames[cmd >> 3] & m))
        return 0;
    frames[cmd >> 3] &= (uint8_t)~m;
    return 1;
}

/* @ms, or until something was asked */
static void wait_ms(uint32_t ms)
{
    for (uint32_t t0 = ticks(); !quit && ticks() - t0 < ms * TICKS_PER_MS;) {
        pump();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

/* a frame with command @cmd within @ms: 1, else 0 */
static int wait_frame(uint8_t cmd, uint32_t ms)
{
    for (uint32_t t0 = ticks(); !quit && ticks() - t0 < ms * TICKS_PER_MS;) {
        pump();
        if (got(cmd))
            return 1;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return 0;
}

/* *@flag set within @ms */
static int wait_flag(volatile int *flag, uint32_t ms)
{
    for (uint32_t t0 = ticks(); !quit && ticks() - t0 < ms * TICKS_PER_MS;) {
        pump();
        if (*flag)
            return 1;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return 0;
}

static void send0(uint8_t cmd)
{
    bt_send(cmd, 0, 0);
}

static void send1(uint8_t cmd, uint8_t v)
{
    bt_send(cmd, &v, 1);
}

/* ---- power */

/* every pin low, the UART off (stock step 18, 0x20010d70) */
static void power_off(void)
{
    if (bt.on)
        uart_off();
    bt.on = 0;
    pins_output(4, BTPWS, 0);
    pins_output(4, BTRST, 0);
    pins_output(5, CPU_DEMP, 0);            /* nothing high into an unpowered module */
    radio_sub2_bt = 0;                      /* BT_TEST, BTHOP low */
    radio_sub2_send();
    forget_links();
}

/* Power it and start it (stock steps 0..4, 0x20010b10 on): 1 when it sent
 * its start message ("15") */
static int power_on(void)
{
    pins_output(4, BTRST, 0);               /* held in reset */
    pins_output(4, BTPWS, 1);               /* its supply on */
    LOGI("BT on: powering the module");
    vTaskDelay(pdMS_TO_TICKS(16));

    radio_sub2_bt = 0x10;                   /* BT_TEST low, BTHOP high */
    /* BTHOP must be high before reset goes off: written out here, as the
     * radio's loop may not run yet (the DSP still starting) */
    radio_sub2_send();
    for (uint32_t t0 = ticks(); (radio_sub2_sent & 0x18) != 0x10;) {
        if (ticks() - t0 > 1000 * TICKS_PER_MS) {
            LOGW("BT: BTHOP not written out to the sub-CPU");
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    pins_output(5, CPU_DEMP, 1);            /* high, as stock's UART start */
    pins_output(4, BTRST, 1);               /* reset off */
    memset(frames, 0, sizeof frames);
    uart_on();
    bt.on = 1;

    return wait_frame(0x15, 1500);          /* "15": it has started */
}

/* Ask it what it has (stock steps 5..16): its version, name, address, the
 * devices paired with it; each answer waited for 0.5 s at most, as stock */
static void start_up(void)
{
    static const uint8_t settings[4] = { 0, 0, 0, 0 };

    /* Its "18" asks for the headset settings. Stock answers 4 bytes: its
     * settings 0x446, 0x447 (One-Touch PTT, PTT beep [inferred]) and two
     * more of its own; ours all 0 until the menu has them. */
    if (wait_frame(0x18, 500))
        bt_send(0x18, settings, 4);

    send0(0x0F);                            /* its version */
    wait_frame(0x0F, 500);
    send0(0x12);                            /* its name */
    wait_frame(0x12, 500);
    send1(0x0E, 0);                         /* its address */
    wait_frame(0x0E, 500);
    send1(0x0E, 1);
    wait_frame(0x0E, 500);

    bt.paired = 0;                          /* the paired devices: one 0C each */
    list_done = 0;
    send0(0x0C);
    wait_flag(&list_done, 500);

    send1(0x01, 1);
    wait_frame(0x01, 500);
    LOGI("BT ready: %d paired", bt.paired);
}

/* ---- idle (stock step 21, 0x20012538 on) */

/* 08 00 pp addr: the headset disconnected, before the module goes off
 * (stock 0x2000f9a0, frame 0x20016b3c). pp from the paired entry's kind:
 * stock 3 for kind 4, 1 for kind 2, else 0; 0 for the user's headset
 * [HW, 2026-12-12: 08 00 00 addr answered 20 addr (the audio link
 * closed), then 08 00 addr, about 0.4 s]. Without it, the module just
 * powered off, the headset did not know the link was gone and kept to
 * it until its own time-out: it took some 16 s after our start before
 * it could be connected again. */
static void disconnect_headset(void)
{
    uint8_t c[8] = { 0 };

    memcpy(c + 2, bt.addr, 6);
    (void)got(0x08);
    bt_send(0x08, c, 8);
    wait_frame(0x08, 1500);
}

/* 07 00 addr 01: connect the first paired device, profile 0, automatic
 * (stock's automatic connect, 0x200120ec). Answer (stock step 61): 07 00
 * 00 addr 00 connected, 07 01 20 not this time. 0 if no answer at all. */
static int connect_headset(void)
{
    uint8_t c[8] = { 0 };

    memcpy(c + 1, bt.addr, 6);
    c[7] = 1;
    (void)got(0x07);                        /* an answer left from before: not this one's */
    bt_send(0x07, c, 8);
    conn_tries++;
    /* its answer, or the headset connected meanwhile by itself (16 addr
     * 00, or its PTT): then on at once, to the audio link. Its answer
     * (07 01 20) still comes about 5 s later; waiting for that kept the
     * headset without audio for those seconds [HW, 2026-12-12]. */
    int answered = 0;

    for (uint32_t t0 = ticks(); !quit && ticks() - t0 < CONNECT_ANSWER_MS * TICKS_PER_MS;) {
        pump();
        if (got(0x07) || bt.connected) {
            answered = 1;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    conn_t0 = ticks();
    return answered || quit;
}

static void idle(void)
{
    uint32_t ready_t0 = ticks();
    int was_connected = 0, asked_to = 0, lost = 0;

    conn_tries = 0;
    conn_lost = 0;                          /* a start-up: connect at once */
    while (!quit) {
        wait_ms(10);
        if (quit)
            break;

        if (bt.connected && !was_connected)
            LOGI("BT: headset connected, %lu ms after %s (%s)",
                 (unsigned long)((ticks() - ready_t0) / TICKS_PER_MS),
                 lost ? "the link was lost" : "start-up", asked_to ? "our connect" : "by itself");
        if (!bt.connected && was_connected) {   /* lost: timed from here */
            ready_t0 = ticks();
            asked_to = 0;
            lost = 1;
        }
        was_connected = bt.connected;

        /* not connected: connect (the headset may also connect by itself
         * meanwhile: connect_headset()); how often: CONNECT_GAP_MS above */
        uint32_t gap = conn_tries ? CONNECT_GAP_MS : conn_lost ? LOST_WAIT_MS : 0;

        if (bt.paired && !bt.connected && ticks() - conn_t0 >= gap * TICKS_PER_MS) {
            asked_to = 1;
            if (!connect_headset()) {
                LOGW("BT: no answer to the connect; again");
                LOGW("BT: rx irqs %u bytes %u, SCSCR %04x SCFSR %04x SCFDR %04x SCLSR %04x, RXD pin %d",
                     bt.rx_irqs, bt.rx_bytes, SCSCR, SCFSR, SCFDR, SCLSR, !!(PPR(7) & BT_RXD));
                LOGW("BT: port 7 PMC %04x PFC %04x PFCE %04x PFCAE %04x PIPC %04x (TxD, RxD: %04x)",
                     PMC(7), PFC(7), PFCE(7), PFCAE(7), PIPC(7), BT_TXD | BT_RXD);
            }
            continue;
        }

        /* connected: the audio link open, all the time (stock step 67; it
         * may first answer "busy", then "opened"). Stock opens it only
         * while audio is wanted (0x20380084: the receiver's audio, the
         * transmitter, ...) and closes it after (step 66, 1B), but opening
         * takes about 1.1 s: the first second after the headset's PTT was
         * lost [HW, 2026-12-12]. Closed only by the console ("bt link
         * off") or by the headset; then opened again AUDIO_GAP_MS later. */
        if (bt.link_auto && bt.connected && !bt.audio &&
            ticks() - audio_t0 >= AUDIO_GAP_MS * TICKS_PER_MS) {
            bt_send(0x1A, bt.addr, 6);
            audio_t0 = ticks();
            wait_flag(&bt.audio, 3000);
        }
    }
}

/* ---- the task */

static void bt_task(void *arg)
{
    (void)arg;
    for (;;) {
        int on, was_on;

        while (asked == -1)                 /* off: wait to be asked */
            vTaskDelay(pdMS_TO_TICKS(10));
        on = asked;
        asked = -1;
        quit = 0;

        /* off first: told so (stock steps 17, 18), then the pins */
        was_on = bt.on;
        if (bt.on) {
            stopping = 1;
            if (bt.connected)
                disconnect_headset();
            send0(0x00);
            wait_frame(0x00, 1000);         /* its answer 00, 1 s at most (stock step 17) */
            stopping = 0;
        }
        power_off();
        if (!on) {
            LOGI("BT off");
            continue;
        }

        /* On: at once, as stock, when it was off (the power-off and "boot"
         * tell it and switch it off: bt_off_wait); 1 s off first when we
         * have just switched it off. Without its "15" (it was left powered,
         * after a crash of ours): off 10 s, as a short off leaves it
         * silent, and again, 3 times. */
        int tries;

        for (tries = 0; tries < 3 && !quit; tries++) {
            wait_ms(tries ? 10000 : was_on ? 1000 : 0);
            if (quit)
                break;
            if (power_on())
                break;
            power_off();
            LOGW(tries < 2 ? "BT: no start message; off 10 s and again" : "BT: no start message from the module; left off");
        }
        if (quit || tries == 3)
            continue;

        start_up();
        idle();
    }
}

/* PTT: the module reports the headset's button in frames 1E (found with
 * the user's BT PTT); P5_6 (BTPTT) is the wire stock also reads. */
int bt_ptt(void)
{
    return bt.on && (bt.ptt || (PPR(5) & BTPTT) != 0);
}
