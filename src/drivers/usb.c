/* A USB serial port (CDC-ACM) on the IC-705's USB socket: USB0 of the
 * RZ/A1H in function mode, polled.
 *
 * The path to the socket (service manual p87, MAIN UNIT 8/8):
 *
 *   socket - MAX14656 - TUSB2046 hub - port 2: USB0 (USB_0P/0M, VBUS0)
 *                                   - port 4: PCM2901 audio codec
 *
 * - P3_9 (VBUS) is the socket's VBUS, low with a cable in;
 * - P7_13 (UPWS), output high, switches the hub's 3.3 V (USB3R3V) on. The
 *   stock firmware does that only while P3_9 is low, and so does this;
 * - the hub is a USB 1.1 hub: USB0 runs at full speed, 64-byte packets;
 * - VBUS0 at USB0 comes up once the host has set the hub up and switched
 *   its port 2 on. Then D+ is pulled up (SYSCFG0.DPRPU) and the host
 *   enumerates USB0;
 * - the MAX14656 needs no set-up: the stock firmware never addresses it.
 *
 * USB0's start-up is the stock firmware's (seen in the emulator): STBCR7
 * bit 1 cleared, BUSWAIT = 3, SUSPMODE = 0, SYSCFG0.UPLLE (48 MHz on
 * USB_X1, UCKSEL = 0), wait, SUSPMODE.SUSM, SYSCFG0.USBE. Register use as
 * the Linux renesas_usbhs driver on the RZ/A1: the hardware answers
 * SET_ADDRESS itself. CFIFO in 32-bit mode; a packet's last 1 to 3 bytes
 * go in as the stock firmware writes them (fifo_put).
 *
 * Pipes: DCP (endpoint 0), pipe 1 bulk OUT (EP1), pipe 2 bulk IN (EP2),
 * pipe 6 interrupt IN (EP3, the CDC notification endpoint, never used). */
#include <stdint.h>
#include "board.h"
#include "usb.h"


#define STBCR7   REG8(0xFCFE0430)
#define MSTP71   (1u << 1)              /* USB0 */

#define P7       REG16(0xFCFE301C)
#define PM7      REG16(0xFCFE331C)
#define PMC7     REG16(0xFCFE341C)
#define PPR3     REG16(0xFCFE320C)
#define PIBC3    REG16(0xFCFE700C)
#define UPWS     (1u << 13)             /* P7_13 */
#define VBUS     (1u << 9)              /* P3_9, low = cable in */

#define USB0      0xE8010000u
#define SYSCFG0   REG16(USB0 + 0x00)
#define BUSWAIT   REG16(USB0 + 0x02)
#define SYSSTS0   REG16(USB0 + 0x04)
#define DVSTCTR0  REG16(USB0 + 0x08)
#define CFIFO     REG32(USB0 + 0x14)
#define CFIFO_H   REG16(USB0 + 0x16)    /* 16 bits into the 32-bit port */
#define CFIFO_B3  REG8(USB0 + 0x17)     /* 8 bits */
#define CFIFOSEL  REG16(USB0 + 0x20)
#define CFIFOCTR  REG16(USB0 + 0x22)
#define INTENB0   REG16(USB0 + 0x30)
#define INTENB1   REG16(USB0 + 0x32)
#define BRDYENB   REG16(USB0 + 0x36)
#define NRDYENB   REG16(USB0 + 0x38)
#define BEMPENB   REG16(USB0 + 0x3A)
#define SOFCFG    REG16(USB0 + 0x3C)
#define INTSTS0   REG16(USB0 + 0x40)
#define BRDYSTS   REG16(USB0 + 0x46)
#define NRDYSTS   REG16(USB0 + 0x48)
#define BEMPSTS   REG16(USB0 + 0x4A)
#define USBADDR   REG16(USB0 + 0x50)
#define USBREQ    REG16(USB0 + 0x54)
#define USBVAL    REG16(USB0 + 0x56)
#define USBINDX   REG16(USB0 + 0x58)
#define USBLENG   REG16(USB0 + 0x5A)
#define DCPMAXP   REG16(USB0 + 0x5E)
#define DCPCTR    REG16(USB0 + 0x60)
#define PIPESEL   REG16(USB0 + 0x64)
#define PIPECFG   REG16(USB0 + 0x68)
#define PIPEBUF   REG16(USB0 + 0x6A)
#define PIPEMAXP  REG16(USB0 + 0x6C)
#define PIPEPERI  REG16(USB0 + 0x6E)
#define PIPECTR(n) REG16(USB0 + 0x70 + 2 * ((n) - 1))
#define SUSPMODE  REG16(USB0 + 0x102)

#define USBE   (1u << 0)
#define UPLLE  (1u << 1)
#define DPRPU  (1u << 4)
#define SUSM   (1u << 14)

#define VBINT  (1u << 15)
#define DVST   (1u << 12)
#define CTRT   (1u << 11)
#define VBSTS  (1u << 7)
#define VALID  (1u << 3)
#define DVSQ(s) (((s) >> 4) & 7)
#define CTSQ(s) ((s) & 7)

#define MBW32  (2u << 10)
#define MBW_MASK (3u << 10)
#define ISEL   (1u << 5)
#define BVAL   (1u << 15)
#define BCLR   (1u << 14)
#define FRDY   (1u << 13)
#define DTLN(c) ((c) & 0xFFF)

#define PID_NAK   0u
#define PID_BUF   1u
#define PID_STALL 2u
#define CCPL      (1u << 2)
#define SQCLR     (1u << 8)
#define SQSET     (1u << 7)             /* the next packet DATA1 */
#define ACLRM     (1u << 9)

#define TYPE_BULK (1u << 14)
#define TYPE_INT  (2u << 14)
#define SHTNAK    (1u << 7)
#define DIR_IN    (1u << 4)

#define PIPE_OUT  1
#define PIPE_IN   2
#define PIPE_NOTE 6
#define EP_OUT    0x01
#define EP_IN     0x82
#define EP_NOTE   0x83
#define MAXP      64

/* ----------------------------------------------------------- descriptors */

static const uint8_t dev_desc[18] = {
    18, 1, 0x00, 0x02,          /* USB 2.0 */
    0xEF, 0x02, 0x01,           /* composite with an interface association */
    64,                         /* control packets */
    0x09, 0x12, 0x01, 0x00,     /* 1209:0001, the pid.codes test ID */
    0x00, 0x01,                 /* device release 1.00 */
    1, 2, 0,                    /* manufacturer, product, no serial number */
    1,
};

#define CFG_LEN 75
static const uint8_t cfg_desc[CFG_LEN] = {
    9, 2, CFG_LEN, 0, 2, 1, 0, 0xC0, 50,    /* self powered, 100 mA */
    8, 11, 0, 2, 2, 2, 1, 0,                /* interfaces 0-1: CDC-ACM */
    9, 4, 0, 0, 1, 2, 2, 1, 0,              /* interface 0: communication */
    5, 0x24, 0x00, 0x10, 0x01,              /* header, CDC 1.10 */
    5, 0x24, 0x01, 0x00, 1,                 /* call management */
    4, 0x24, 0x02, 0x02,                    /* ACM: line coding, line state */
    5, 0x24, 0x06, 0, 1,                    /* union: 0 controls 1 */
    7, 5, EP_NOTE, 3, 8, 0, 16,             /* notifications, 16 ms */
    9, 4, 1, 0, 2, 0x0A, 0, 0, 0,           /* interface 1: data */
    7, 5, EP_OUT, 2, MAXP, 0, 0,
    7, 5, EP_IN, 2, MAXP, 0, 0,
};

static const uint8_t str_langs[4] = { 4, 3, 0x09, 0x04 };
static const char *const strings[] = { 0, "IC-705 homebrew", "IC-705 SD boot" };

/* ------------------------------------------------------------- state */

static enum usb_state state;
static struct usb_stats stats;
static uint8_t configuration;
static uint8_t line_coding[7] = { 0x00, 0xC2, 0x01, 0x00, 0, 0, 8 };   /* 115200 8N1 */
static uint16_t line_state;
static uint32_t vbus_since;
static int vbus_stable;

#define RX_SIZE 1024
#define TX_SIZE 4096
static uint8_t rxq[RX_SIZE], txq[TX_SIZE];
static unsigned rx_head, rx_tail, tx_head, tx_tail;

static uint32_t ms_since(uint32_t t)
{
    return (ticks() - t) / TICKS_PER_MS;
}

static void wait_us(uint32_t us)
{
    uint32_t t = ticks();

    while (ticks() - t < us * (TICKS_PER_MS / 1000))
        ;
}

/* clear INTSTS0 bits: write 0 to them, 1 to the others */
static void int_clear(uint16_t bits)
{
    INTSTS0 = (uint16_t)~bits;
}

/* CFIFO to pipe @n; for the DCP, @write sets the direction */
static int fifo_select(int n, int write)
{
    uint16_t sel = MBW32 | (write ? ISEL : 0) | n;
    uint32_t t = ticks();

    CFIFOSEL = sel;
    while ((CFIFOSEL & (ISEL | 0xF)) != (sel & (ISEL | 0xF)))
        if (ms_since(t) > 5)
            return -1;
    return 0;
}

static int fifo_ready(int timeout_ms)
{
    uint32_t t = ticks();

    for (;;) {
        if (CFIFOCTR & FRDY)
            return 0;
        if (ms_since(t) >= (uint32_t)timeout_ms)
            return -1;
    }
}

/* write one packet (n <= the pipe's maximum) into the selected pipe; a
 * short one is sent with BVAL */
static void fifo_put(const uint8_t *p, int n, int maxp)
{
    int i = 0;

    for (; i + 4 <= n; i += 4)
        CFIFO = p[i] | p[i + 1] << 8 | p[i + 2] << 16 | (uint32_t)p[i + 3] << 24;
    /* The last 1 to 3 bytes. In 32-bit mode a narrower access goes to the
     * port's top end: one byte at CFIFO + 3, two at CFIFO + 2, as the stock
     * firmware writes them; at CFIFO + 0 or + 1 they do not arrive as such.
     * Three bytes do not go in that way (two, then one, is not taken on the
     * radio): for them the port goes to 8-bit mode, as Renesas's own code
     * does it, the bytes at CFIFO + 3, then back to 32 bits. */
    if (n - i == 3) {
        uint16_t sel = CFIFOSEL;

        CFIFOSEL = sel & ~MBW_MASK;
        for (int k = 0; k < 100 && (CFIFOSEL & MBW_MASK); k++)
            ;
        CFIFO_B3 = p[i];
        CFIFO_B3 = p[i + 1];
        CFIFO_B3 = p[i + 2];
        if (n < maxp)
            CFIFOCTR = BVAL;
        CFIFOSEL = sel;
        return;
    }
    if (n - i == 2)
        CFIFO_H = p[i] | p[i + 1] << 8;
    else if (n - i == 1)
        CFIFO_B3 = p[i];
    if (n < maxp)
        CFIFOCTR = BVAL;
}

static int fifo_get(uint8_t *p, int max)
{
    int n = DTLN(CFIFOCTR);

    if (n == 0) {
        CFIFOCTR = BCLR;                /* a zero-length packet */
        return 0;
    }
    if (n > max)
        n = max;
    for (int i = 0; i < n; i += 4) {
        uint32_t w = CFIFO;

        for (int j = 0; j < 4 && i + j < n; j++)
            p[i + j] = w >> (8 * j);
    }
    return n;
}

/* ------------------------------------------------------- control pipe */

static void dcp_stall(void)
{
    DCPCTR = PID_STALL;
}

/* status stage, or a request without data: done */
static void dcp_done(void)
{
    DCPCTR = PID_BUF | CCPL;
}

/* the next packet of a control read, as the stock firmware does it: the
 * DCP's buffer empty (BEMP), the flag cleared, the DCP selected again. FRDY
 * alone, without selecting again, does not come back on the radio. */
static int dcp_next(int timeout_ms)
{
    uint32_t t = ticks();

    for (;;) {
        if (BEMPSTS & 1) {
            BEMPSTS = (uint16_t)~1u;
            return fifo_select(0, 1);
        }
        if (!fifo_select(0, 1) && (CFIFOCTR & FRDY))
            return 0;
        if (ms_since(t) >= (uint32_t)timeout_ms) {
            stats.timeouts++;
            return -1;
        }
    }
}

/* control read: send @n bytes (at most what the host asked for) */
static void dcp_send(const uint8_t *p, int n)
{
    int want = USBLENG;

    if (n > want)
        n = want;
    if (fifo_select(0, 1)) {
        dcp_stall();
        return;
    }
    /* as the stock firmware: buffer cleared, the first packet in, then
     * BUF with the data stage's toggle set to DATA1 (the hardware does not
     * do it after a SETUP: without it the host drops the packet as a
     * repeat and gives up, "Code 43") */
    CFIFOCTR = BCLR;
    for (int off = 0;; ) {
        int k = n - off > 64 ? 64 : n - off;

        if (off && dcp_next(50))        /* the host stopped asking */
            return;
        fifo_put(p + off, k, 64);
        if (!off) {
            BEMPSTS = (uint16_t)~1u;
            DCPCTR = SQSET | PID_BUF;
        }
        off += k;
        if (k < 64 || off >= want)
            return;                     /* short packet, or all asked for */
        if (off >= n) {                 /* a whole packet ended the data: */
            if (!dcp_next(50))          /* a zero-length packet ends it */
                CFIFOCTR = BVAL;
            return;
        }
    }
}

/* control write: receive the data stage */
static int dcp_receive(uint8_t *p, int max)
{
    int n = 0, want = USBLENG;

    if (fifo_select(0, 0))
        return -1;
    BRDYSTS = (uint16_t)~1u;
    DCPCTR = SQSET | PID_BUF;           /* the data stage starts with DATA1 */
    while (n < want) {
        uint32_t t = ticks();

        while (!(BRDYSTS & 1))          /* a packet in the DCP's buffer */
            if (ms_since(t) >= 50) {
                stats.timeouts++;
                return -1;
            }
        BRDYSTS = (uint16_t)~1u;
        if (fifo_select(0, 0) || fifo_ready(5))
            return -1;
        n += fifo_get(p + n, max - n);
        if (n >= max)
            break;
    }
    return n;
}

static void string_desc(int i)
{
    uint8_t d[2 + 2 * 32];
    const char *s = strings[i];
    int n = 0;

    while (s[n] && n < 32) {
        d[2 + 2 * n] = s[n];
        d[3 + 2 * n] = 0;
        n++;
    }
    d[0] = 2 + 2 * n;
    d[1] = 3;
    dcp_send(d, d[0]);
}

static int running;                     /* between usb_init() and usb_stop() */
static int tx_busy;                     /* a packet waits in pipe 2's buffer */

static void pipe_setup(int n, uint16_t cfg, uint16_t buf, uint16_t maxp, uint16_t ctr_pid)
{
    PIPECTR(n) = PID_NAK;
    PIPESEL = n;
    PIPECFG = cfg;
    PIPEBUF = buf;
    PIPEMAXP = maxp;
    PIPEPERI = 0;
    PIPESEL = 0;
    PIPECTR(n) = ACLRM;                 /* empty the buffer */
    PIPECTR(n) = 0;
    PIPECTR(n) = SQCLR;                 /* DATA0 */
    PIPECTR(n) = ctr_pid;
}

static void pipes_on(void)
{
    /* buffers: 64 bytes each (BUFSIZE 0), numbers 8 and 9; pipe 6 has its own */
    /* no SHTNAK: it would set the OUT pipe to NAK after each short packet.
     * Pipe 6's buffer is number 4, as the stock firmware's (0 to 3 are the
     * DCP's) */
    pipe_setup(PIPE_OUT, TYPE_BULK | (EP_OUT & 0xF), 0 << 10 | 8, MAXP, PID_BUF);
    pipe_setup(PIPE_IN, TYPE_BULK | DIR_IN | (EP_IN & 0xF), 0 << 10 | 9, MAXP, PID_BUF);
    pipe_setup(PIPE_NOTE, TYPE_INT | DIR_IN | (EP_NOTE & 0xF), 0 << 10 | 4, 8, PID_NAK);
    BRDYSTS = (uint16_t)~(1u << PIPE_OUT);
    BEMPSTS = (uint16_t)~(1u << PIPE_IN);
    tx_busy = 0;
}

static void pipes_off(void)
{
    PIPECTR(PIPE_OUT) = PID_NAK;
    PIPECTR(PIPE_IN) = PID_NAK;
    PIPECTR(PIPE_NOTE) = PID_NAK;
    rx_head = rx_tail = tx_head = tx_tail = 0;
    tx_busy = 0;
}

static void setup_packet(void)
{
    uint16_t req = USBREQ, val = USBVAL, idx = USBINDX;
    uint8_t type = req & 0xFF, r = req >> 8;
    uint8_t b[8];

    stats.setups++;
    switch (type << 8 | r) {
    case 0x8006:                        /* GET_DESCRIPTOR */
        switch (val >> 8) {
        case 1:
            dcp_send(dev_desc, sizeof dev_desc);
            return;
        case 2:
            dcp_send(cfg_desc, sizeof cfg_desc);
            return;
        case 3:
            if ((val & 0xFF) == 0)
                dcp_send(str_langs, sizeof str_langs);
            else if ((val & 0xFF) < sizeof strings / sizeof strings[0])
                string_desc(val & 0xFF);
            else
                dcp_stall();
            return;
        }
        dcp_stall();                    /* device qualifier and others: full speed only */
        return;
    case 0x0005:                        /* SET_ADDRESS: the hardware does it */
        dcp_done();
        return;
    case 0x0009:                        /* SET_CONFIGURATION */
        if (val > 1) {
            dcp_stall();
            return;
        }
        configuration = val;
        if (val)
            pipes_on();
        else
            pipes_off();
        line_state = 0;
        dcp_done();
        return;
    case 0x8008:                        /* GET_CONFIGURATION */
        b[0] = configuration;
        dcp_send(b, 1);
        return;
    case 0x8000:                        /* GET_STATUS: device */
        b[0] = 1;                       /* self powered */
        b[1] = 0;
        dcp_send(b, 2);
        return;
    case 0x8100:                        /* interface */
    case 0x8200:                        /* endpoint */
        b[0] = b[1] = 0;
        dcp_send(b, 2);
        return;
    case 0x0201:                        /* CLEAR_FEATURE (endpoint halt) */
        if ((idx & 0x7F) == (EP_OUT & 0xF) || (idx & 0x7F) == (EP_IN & 0xF)) {
            int n = (idx & 0x7F) == (EP_OUT & 0xF) ? PIPE_OUT : PIPE_IN;

            PIPECTR(n) = PID_NAK;
            PIPECTR(n) = SQCLR;
            PIPECTR(n) = PID_BUF;
        }
        dcp_done();
        return;
    case 0x0203:                        /* SET_FEATURE (endpoint halt) */
    case 0x0003:                        /* SET_FEATURE (device) */
    case 0x0001:                        /* CLEAR_FEATURE (device) */
    case 0x010B:                        /* SET_INTERFACE */
        dcp_done();
        return;
    case 0x810A:                        /* GET_INTERFACE */
        b[0] = 0;
        dcp_send(b, 1);
        return;
    case 0x2120:                        /* CDC SET_LINE_CODING */
        if (dcp_receive(b, 7) == 7)
            for (int i = 0; i < 7; i++)
                line_coding[i] = b[i];
        return;                         /* the status stage comes as CTRT */
    case 0xA121:                        /* CDC GET_LINE_CODING */
        dcp_send(line_coding, 7);
        return;
    case 0x2122:                        /* CDC SET_CONTROL_LINE_STATE */
        line_state = val;
        dcp_done();
        return;
    case 0x2123:                        /* CDC SEND_BREAK */
        dcp_done();
        return;
    }
    dcp_stall();
}

/* --------------------------------------------------------------- data */

static void move_data(void)
{
    /* host to us: a packet is in when the pipe's BRDY is set (as the stock
     * firmware and Linux's renesas_usbhs wait for it); then FRDY comes a
     * few microseconds after the pipe is selected */
    while ((BRDYSTS & (1u << PIPE_OUT)) && RX_SIZE - (rx_head - rx_tail) >= MAXP) {
        uint8_t p[MAXP];
        int n;

        BRDYSTS = (uint16_t)~(1u << PIPE_OUT);
        if (fifo_select(PIPE_OUT, 0) || fifo_ready(2))
            break;
        n = fifo_get(p, MAXP);
        for (int i = 0; i < n; i++)
            rxq[rx_head++ % RX_SIZE] = p[i];
        stats.rx += n;
    }
    /* us to the host: a packet at a time, the next once the buffer is
     * empty again (BEMP) */
    if (tx_busy && (BEMPSTS & (1u << PIPE_IN))) {
        BEMPSTS = (uint16_t)~(1u << PIPE_IN);
        tx_busy = 0;
    }
    if (!tx_busy && tx_head != tx_tail) {
        uint8_t p[MAXP];
        int n = 0;

        if (fifo_select(PIPE_IN, 1) || fifo_ready(2))
            return;
        while (n < MAXP && tx_tail != tx_head)
            p[n++] = txq[tx_tail++ % TX_SIZE];
        BEMPSTS = (uint16_t)~(1u << PIPE_IN);
        fifo_put(p, n, MAXP);
        tx_busy = 1;
        stats.tx += n;
    }
}

/* ------------------------------------------------------------- public */

void usb_init(void)
{
    running = 1;
    STBCR7 &= ~MSTP71;                  /* USB0's module clock */
    (void)STBCR7;
    PIBC3 |= VBUS;                      /* read P3_9 */
    PMC7 &= ~UPWS;
    P7 &= ~UPWS;                        /* hub off until a cable is in */
    PM7 &= ~UPWS;

    /* as the stock firmware */
    BUSWAIT = 3;
    REG16(USB0 + 0x10) = 0;
    REG16(USB0 + 0x12) = 0;
    SUSPMODE = 0;
    SYSCFG0 = UPLLE;                    /* USB_X1, 48 MHz */
    wait_us(1000);
    SUSPMODE = SUSM;
    SYSCFG0 = UPLLE | USBE;
    DVSTCTR0 = 0;
    INTENB0 = 0;
    INTENB1 = 0;
    /* BRDYSTS and BEMPSTS are set only for pipes enabled here (the stock
     * firmware enables the DCP's BEMP before each control read). INTENB0
     * stays 0: no interrupt reaches the CPU, all is polled. */
    BRDYENB = 1u << 0 | 1u << PIPE_OUT | 1u << PIPE_IN;
    NRDYENB = 0;
    BEMPENB = 1u << 0 | 1u << PIPE_IN;
    SOFCFG = 0;
    DCPMAXP = 64;
    int_clear(0xFFFF);
    BRDYSTS = 0;
    BEMPSTS = 0;
    state = USB_NO_CABLE;
}

void usb_poll(void)
{
    uint16_t st;
    int cable = !(PPR3 & VBUS);

    if (!running)
        return;

    /* the cable: power the hub while it is in */
    if (!cable) {
        if (state != USB_NO_CABLE) {
            SYSCFG0 &= ~DPRPU;
            pipes_off();
            configuration = 0;
            line_state = 0;
            P7 &= ~UPWS;
            state = USB_NO_CABLE;
        }
        return;
    }
    if (state == USB_NO_CABLE) {
        P7 |= UPWS;
        state = USB_HUB;
        vbus_stable = 0;
    }

    st = INTSTS0;
    if (st & VBINT)
        int_clear(VBINT);
    /* VBUS0: the hub's port 2, debounced over 10 ms */
    if (st & VBSTS) {
        if (!vbus_stable) {
            vbus_since = ticks();
            vbus_stable = 1;
        } else if (vbus_stable == 1 && ms_since(vbus_since) >= 10) {
            vbus_stable = 2;
            SYSCFG0 |= DPRPU;           /* attach: D+ pull-up */
            state = USB_ATTACHED;
        }
    } else if (vbus_stable) {
        vbus_stable = 0;
        SYSCFG0 &= ~DPRPU;
        pipes_off();
        configuration = 0;
        line_state = 0;
        state = USB_HUB;
    }
    if (vbus_stable < 2)
        return;

    if (st & DVST) {
        int_clear(DVST);
        if (DVSQ(st) == 1) {            /* bus reset: default state */
            stats.resets++;
            pipes_off();
            configuration = 0;
            line_state = 0;
        }
    }
    if (st & VALID) {
        int_clear(VALID | CTRT);
        setup_packet();
    } else if (st & CTRT) {
        int_clear(CTRT);
        if (CTSQ(st) == 2 || CTSQ(st) == 4)
            dcp_done();                 /* the status stage */
    }
    stats.address = USBADDR & 0x7F;

    if (configuration)
        move_data();
    state = !configuration ? USB_ATTACHED : (line_state & 1) ? USB_OPEN : USB_CONFIGURED;
}

enum usb_state usb_state(void)
{
    return state;
}

const char *usb_state_name(enum usb_state s)
{
    static const char *const names[] = {
        "no cable", "hub powered, waiting for the host", "attached, being set up",
        "ready, port closed", "port open",
    };

    return names[s];
}

const struct usb_stats *usb_stats(void)
{
    return &stats;
}

int usb_read(uint8_t *buf, int max)
{
    int n = 0;

    while (n < max && rx_tail != rx_head)
        buf[n++] = rxq[rx_tail++ % RX_SIZE];
    return n;
}

int usb_write(const void *buf, int n)
{
    const uint8_t *p = buf;
    int i = 0;

    if (!configuration)
        return 0;
    while (i < n && tx_head - tx_tail < TX_SIZE)
        txq[tx_head++ % TX_SIZE] = p[i++];
    return i;
}

void usb_puts(const char *s)
{
    int n = 0;

    while (s[n])
        n++;
    usb_write(s, n);
}

/* Until everything queued has gone to the host, at most @ms. */
void usb_flush(uint32_t ms)
{
    uint32_t t = ticks();

    /* the queue empty and its last packet taken by the host */
    while ((tx_head != tx_tail || tx_busy) && configuration && ms_since(t) < ms)
        usb_poll();
}

/* Detach and switch the hub off: as before usb_init(), for the next program. */
void usb_stop(void)
{
    if (!running)
        return;                         /* stopped already: USB0 has no clock */
    running = 0;
    SYSCFG0 &= ~DPRPU;
    wait_us(10000);                     /* the host sees the device go */
    pipes_off();
    configuration = 0;
    line_state = 0;
    SYSCFG0 = 0;
    SUSPMODE = 0;
    P7 &= ~UPWS;
    STBCR7 |= MSTP71;
    (void)STBCR7;
    state = USB_NO_CABLE;
}
