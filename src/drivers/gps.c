/* The GNSS receiver: IC181, a Sony GSU-141A module (CXD5603 class) on the
 * front unit [SM p78].
 *
 * Wiring [SM p78, p85; checked on the radio 2026-12-12]:
 *   P11_1  GPSPWS    out  high: its supply (GPS3R3V, through Q181) on
 *   P11_2  GPS_RST   out  low: held in reset (its NRST)
 *   P4_14  GPS_TXD   SCIF2 TxD -> its UART0_RX (function 7)
 *   P4_15  GPS_RXD   SCIF2 RxD <- its UART0_TX (function 7)
 * Its GPIO0 goes only to a capacitor (C186) and GPIO1 to nothing, so its
 * 1PPS output, which the CXD5603 puts on a GPIO, reaches nothing: the
 * radio has no PPS.
 *
 * The UART: 115 200 baud 8N1 (SMR 0, BRR 16: P1 / 544 = 117 647, 2 %
 * fast, as stock's table at 0x2030BF48 has it).
 *
 * The protocol is Sony's: a command "@NAME args\r\n" is answered
 * "[NAME] Done\r\n" (or an error line); what it finds comes as NMEA 0183
 * sentences ("$GNRMC,...*hh\r\n"). Stock's commands, in the order of its
 * table at 0x2030C0B0 [FW]: GSOP 1 1000 0 (positioning, every 1000 ms),
 * GSBA 1, GNS 0x.. (which systems), BSSL 0x000040EF (which sentences:
 * GGA GLL GSA GSV RMC VTG ZDA and bit 14), ABPT 60, ABUP 1, AEPS 1,
 * PSPM 0x1, then GSP (a hot start: it uses what it saved) or GCD (a cold
 * start). At power-off: GSTP (stop) and BUP (save for the next hot start).
 *
 * The GPS task starts it (or switches it off: gps_set_on, kept in
 * SETTINGS.BIN by the GPS page), reads its lines and keeps struct gps up
 * to date; everything else only reads that. */

#define LOG_TAG "gps"
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
#include "board.h"
#include "gps.h"
#include "irq.h"
#include "lib.h"
#include "log.h"
#include "pins.h"

#define STBCR4      REG8(0xFCFE0424)        /* bit 5: SCIF2 */
#define SCIF2       0xE8008000
#define SCSMR       REG16(SCIF2 + 0x00)
#define SCBRR       REG8(SCIF2 + 0x04)
#define SCSCR       REG16(SCIF2 + 0x08)
#define SCFTDR      REG8(SCIF2 + 0x0C)
#define SCFSR       REG16(SCIF2 + 0x10)
#define SCFRDR      REG8(SCIF2 + 0x14)
#define SCFCR       REG16(SCIF2 + 0x18)
#define SCFDR       REG16(SCIF2 + 0x1C)     /* 12:8 bytes to send, 4:0 received */
#define SCSPTR      REG16(SCIF2 + 0x20)
#define SCLSR       REG16(SCIF2 + 0x24)     /* bit 0: overrun */
#define SCSCR_TE    0x20
#define SCSCR_RE    0x10
#define SCSCR_RIE   0x40
#define SCSCR_REIE  0x08
/* SCIF2's interrupts: BRI 229, ERI 230, RXI 231 (TXI 232 not used) */
#define SCIF2_IRQ0  229
#define SCIF2_NIRQ  3

#define GPSPWS      (1u << 1)               /* P11 */
#define GPS_RST     (1u << 2)
#define GPS_TXD     (1u << 14)              /* P4 */
#define GPS_RXD     (1u << 15)

/* the systems it uses (GNS): bit 0 GPS, 1 GLONASS, 3 QZSS L1C/A. Stock's
 * GPS Select offers only "GPS/QZSS/GLONASS" and "GPS Only"; bits 6 and 7
 * (BeiDou, Galileo on Sony's later parts) are accepted but no satellite
 * of theirs ever shows [radio, 2026-12-12]. */
#define GNS_SYSTEMS "0x0B"

struct gps_state gps = { .fix_type = 1, .hdop_x10 = -1 };

static uint32_t now_ms(void)
{
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

/* ------------------------------------------------------------ the UART */

static uint8_t rx_ring[2048];               /* about 0.2 s of its output */
static volatile unsigned rx_in, rx_out;

static void scif2_irq(void)
{
    while (SCFDR & 0x1F) {
        uint8_t c = SCFRDR;
        unsigned n = (rx_in + 1) % sizeof rx_ring;

        gps.rx_bytes++;
        if (n != rx_out) {
            rx_ring[rx_in] = c;
            rx_in = n;
        }
    }
    if (SCLSR & 1) {
        SCLSR = 0;
        gps.overruns++;
    }
    SCFSR = SCFSR & ~0x0093u;               /* ER, BRK, RDF, DR cleared */
    (void)SCFSR;
}

static void uart_on(void)
{
    STBCR4 &= ~0x20;                        /* SCIF2's clock */
    (void)STBCR4;
    SCSCR = 0;
    SCFCR = 6;                              /* both FIFOs reset */
    SCFSR = 0;
    SCLSR = 0;
    SCSMR = 0;                              /* asynchronous, 8N1, P1 */
    SCBRR = 16;                             /* 115 200 baud */
    SCSPTR |= 3;
    SCFCR = 0x30;                           /* receive trigger 1 byte */
    pins_function(4, GPS_TXD | GPS_RXD, 7);
    rx_in = rx_out = 0;
    for (unsigned i = 0; i < SCIF2_NIRQ; i++)
        irq_attach(SCIF2_IRQ0 + i, scif2_irq, IRQ_PRIO_DEFAULT, IRQ_LEVEL);
    SCSCR = SCSCR_TE | SCSCR_RE | SCSCR_RIE | SCSCR_REIE;
}

static void put_byte(uint8_t c)
{
    uint32_t t0 = ticks();

    while ((SCFDR >> 8 & 0x1F) >= 16)
        if (ticks() - t0 > 10 * TICKS_PER_MS)
            return;
    SCFTDR = c;
}

/* ------------------------------------------------------------ its lines */

static char line[128];
static int line_n;

/* the next whole line into line[] (no CR LF), 1; 0 if none yet */
static int next_line(void)
{
    while (rx_out != rx_in) {
        char c = (char)rx_ring[rx_out];

        rx_out = (rx_out + 1) % sizeof rx_ring;
        if (c == '\r' || c == '\n') {
            if (line_n) {
                line[line_n] = 0;
                line_n = 0;
                return 1;
            }
        } else if (c >= ' ' && c <= '~' && line_n < (int)sizeof line - 1) {
            /* printable only: at power-up its UART sends a few NULs,
             * which came in front of @GVI's answer [radio, 2026-12-12] */
            line[line_n++] = c;
        }
    }
    return 0;
}

static int hex_digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* "$...*hh": the checksum (XOR of the bytes between $ and *) right */
static int sum_ok(const char *s)
{
    uint8_t x = 0;

    for (s++; *s && *s != '*'; s++)
        x ^= (uint8_t)*s;
    return *s == '*' && hex_digit(s[1]) == x >> 4 && hex_digit(s[2]) == (x & 15);
}

/* the sentence's fields: f[0] "GNRMC", f[1].. (the commas made ends) */
static int split(char *s, char **f, int max)
{
    int n = 0;

    for (char *p = s + 1; n < max;) {
        f[n++] = p;
        while (*p && *p != ',' && *p != '*')
            p++;
        if (*p != ',') {
            *p = 0;
            break;
        }
        *p++ = 0;
    }
    return n;
}

/* the digits of @s as a number with @decimals decimals ("12.3456", 4 ->
 * 123456); a field that is shorter or longer gets padded or cut */
static int32_t fixed(const char *s, int decimals)
{
    int32_t v = 0;
    int after = -1;

    for (; *s && after < decimals; s++) {
        if (*s == '.')
            after = 0;
        else if (*s >= '0' && *s <= '9') {
            v = v * 10 + (*s - '0');
            if (after >= 0)
                after++;
        }
    }
    for (after = after < 0 ? 0 : after; after < decimals; after++)
        v *= 10;
    return v;
}

static int two(const char *s)
{
    return (s[0] - '0') * 10 + (s[1] - '0');
}

/* "ddmm.mmmmm" (or "dddmm..."), "N"/"S": degrees x 10^6 */
static int32_t angle(const char *s, const char *side)
{
    int32_t v = fixed(s, 5);                /* ddmm x 10^5 */
    int32_t deg = v / 10000000, min_e5 = v % 10000000;
    int32_t d = deg * 1000000 + min_e5 / 6;  /* minutes / 60 */

    return *side == 'S' || *side == 'W' ? -d : d;
}

static void rmc(char **f, int n)
{
    int fix;

    if (n < 10)
        return;
    fix = f[2][0] == 'A';
    if (fix != gps.fix)
        LOGI("%s", fix ? "position fix" : "no position fix");
    gps.fix = fix;
    if (strlen(f[1]) >= 6 && strlen(f[9]) == 6) {
        gps.hh = two(f[1]), gps.mm = two(f[1] + 2), gps.ss = two(f[1] + 4);
        gps.day = two(f[9]), gps.month = two(f[9] + 2), gps.year = 2000 + two(f[9] + 4);
        /* until a satellite has told it the time, it counts from
         * 2080-01-06 00:00 [radio, 2026-12-12]; the time is good before
         * a position fix */
        gps.time_ok = gps.year < 2080;
        gps.rmc_ms = now_ms();
    }
    if (fix && f[3][0] && f[5][0]) {
        gps.lat_e6 = angle(f[3], f[4]);
        gps.lon_e6 = angle(f[5], f[6]);
    }
}

static void gga(char **f, int n)
{
    if (n < 10)
        return;
    gps.hdop_x10 = f[8][0] ? (int)fixed(f[8], 1) : -1;
    gps.quality = f[6][0] ? f[6][0] - '0' : 0;
    gps.sats = f[7][0] ? (int)fixed(f[7], 0) : 0;
    if (f[9][0])
        gps.alt_dm = f[9][0] == '-' ? -fixed(f[9] + 1, 1) : fixed(f[9], 1);
}

/* "$GPGSV,3,1,10,03,26,046,,06,73,250,,...": message 1 of 3, 10 in view,
 * then number, elevation, azimuth, SNR (empty: not heard) for each.
 * Counted for each system (the talker: GP, GL, GA, GB, GQ); a cycle's
 * best SNR across all of them. */
static struct gps_sat next_sat[GPS_SATS];  /* this second's, so far */
static int next_n;
static uint16_t used_prn[48];
static int n_used;

static void gsv(char **f, int n)
{
    static const char talkers[][3] = { "GP", "GL", "GA", "GB", "GQ" };
    int t;

    for (t = 0; t < 5 && strncmp(f[0], talkers[t], 2); t++)
        ;
    if (t == 5 || n < 4)
        return;
    if (f[2][0] == '1' && f[2][1] == 0) {   /* the system's first message */
        gps.in_view[t] = (int)fixed(f[3], 0);
        gps.heard[t] = 0;
    }
    for (int i = 4; i < n; i += 4) {     /* four fields a satellite */
        struct gps_sat *s;
        int snr = i + 3 < n && f[i + 3][0] ? (int)fixed(f[i + 3], 0) : -1;

        if (!f[i][0])
            continue;
        if (snr >= 0) {
            gps.heard[t]++;
            if (snr > gps.best_snr_now)
                gps.best_snr_now = snr;
        }
        if (next_n >= GPS_SATS)
            continue;
        s = &next_sat[next_n++];
        s->prn = (uint16_t)fixed(f[i], 0);
        s->sys = (uint8_t)(s->prn >= 193 && s->prn <= 202 ? GPS_SYS_QZSS : t);
        s->el = (uint8_t)(i + 1 < n ? fixed(f[i + 1], 0) : 0);
        s->az = (uint16_t)(i + 2 < n ? fixed(f[i + 2], 0) : 0);
        s->snr = (int8_t)(snr > 99 ? 99 : snr);
        s->used = 0;
    }
}

/* "$GNGSA,A,3,03,06,..,PDOP,HDOP,VDOP": the fix's type and the satellites
 * in it (twelve fields; one sentence for each system) */
static void gsa(char **f, int n)
{
    if (n < 3)
        return;
    gps.fix_type = f[2][0] ? f[2][0] - '0' : 1;
    for (int i = 3; i < 15 && i < n; i++)
        if (f[i][0] && n_used < (int)(sizeof used_prn / sizeof used_prn[0]))
            used_prn[n_used++] = (uint16_t)fixed(f[i], 0);
}

/* GGA starts each second's sentences: the last second's satellites out */
static void publish(void)
{
    for (int i = 0; i < next_n; i++)
        for (int k = 0; k < n_used; k++)
            if (next_sat[i].prn == used_prn[k])
                next_sat[i].used = 1;
    taskENTER_CRITICAL();
    memcpy(gps.sat, next_sat, sizeof next_sat);
    gps.n_sat = next_n;
    gps.cycle++;
    taskEXIT_CRITICAL();
    next_n = 0;
    n_used = 0;
}

/* the expected answer's name ("GSOP"), and whether it came */
static char waiting_for[8];
static int answered;

static void handle_line(void)
{
    char *f[20];
    int n;

    gps.lines++;
    if (gps.raw)
        LOGI("< %s", line);
    if (line[0] == '[') {                   /* "[NAME] Done" */
        int k = (int)strlen(waiting_for);

        if (k && !strncmp(line + 1, waiting_for, (unsigned)k) && line[1 + k] == ']')
            answered = strncmp(line + 2 + k, " Done", 5) ? -1 : 1;
        return;
    }
    if (line[0] != '$') {                   /* @GVI's version line */
        if (!strcmp(waiting_for, "GVI")) {
            memcpy(gps.version, line, sizeof gps.version - 1);
            gps.version[sizeof gps.version - 1] = 0;
        }
        return;
    }
    if (!sum_ok(line)) {
        gps.bad_sums++;
        return;
    }
    n = split(line, f, 20);
    if (strlen(f[0]) != 5)
        return;
    if (!strcmp(f[0] + 2, "RMC"))           /* any talker: GP, GL, GN */
        rmc(f, n);
    else if (!strcmp(f[0] + 2, "GGA")) {
        publish();
        gga(f, n);
        gps.best_snr = gps.best_snr_now;    /* GGA starts each second's sentences */
        gps.best_snr_now = 0;
    } else if (!strcmp(f[0] + 2, "GSV")) {
        gsv(f, n);
    } else if (!strcmp(f[0] + 2, "GSA")) {
        gsa(f, n);
    }
}

/* its lines, for @ms */
static void pump(uint32_t ms)
{
    for (uint32_t t0 = now_ms(); now_ms() - t0 < ms;) {
        while (next_line())
            handle_line();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* "@cmd\r\n" and its answer, @ms at most: 1 done, -1 an error, 0 none */
static int command_wait(const char *cmd, uint32_t ms)
{
    int k = 0;

    while (cmd[k] && cmd[k] != ' ' && k < (int)sizeof waiting_for - 1)
        waiting_for[k] = cmd[k], k++;
    waiting_for[k] = 0;
    answered = 0;
    put_byte('@');
    for (const char *p = cmd; *p; p++)
        put_byte((uint8_t)*p);
    put_byte('\r');
    put_byte('\n');
    for (uint32_t t0 = now_ms(); !answered && now_ms() - t0 < ms;)
        pump(10);
    if (answered <= 0)
        LOGW("@%s: %s", cmd, answered ? "error" : "no answer");
    waiting_for[0] = 0;
    return answered;
}

static int command(const char *cmd)
{
    return command_wait(cmd, 1000);
}

/* ------------------------------------------------------------ the task */

static char request[48];
static volatile int request_pending;
static volatile int stop_asked = -1;        /* 1 asked, 0 done, -1 never */
static volatile int want_on = -1;           /* gps_set_on(); -1 not told yet */

static void start(void)
{
    int was_off = !(P(11) & GPSPWS);        /* switched off before (stop()) */

    pins_output(11, GPSPWS | GPS_RST, 1);   /* powered, out of reset */
    uart_on();
    gps.on = 1;
    gps.version[0] = 0;
    /* from its supply off it needs about a second before it answers
     * (@GVI after 200 ms went unanswered [radio, 2026-12-12]) */
    pump(was_off ? 1200 : 200);
    if (command("GVI") == 0) {              /* silent: reset it */
        LOGI("no answer: resetting it");
        pins_output(11, GPS_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        pins_output(11, GPS_RST, 1);
        pump(1000);
        command("GVI");
    }
    gps.answering = command("GSOP 1 1000 0") > 0;
    command("GSBA 1");
    command("GNS " GNS_SYSTEMS);
    command("BSSL 0x000040EF");
    command("ABPT 60");
    command("ABUP 1");
    command("AEPS 1");
    command("PSPM 0x1");
    command("GSP");                         /* hot start, from what BUP saved */
    LOGI("started: version %s", gps.version[0] ? gps.version : "?");
}

/* switched off: stopped and saved (as at power-off), then its UART off,
 * its pins inputs (nothing to feed it through them) and its supply off */
static void stop(void)
{
    command_wait("GSTP", 5000);             /* stock waits 5 s for each */
    command_wait("BUP", 5000);
    SCSCR = 0;
    for (unsigned i = 0; i < SCIF2_NIRQ; i++)
        irq_detach(SCIF2_IRQ0 + i);
    pins_gpio(4, GPS_TXD | GPS_RXD);
    pins_input(4, GPS_TXD | GPS_RXD);
    pins_output(11, GPS_RST, 0);
    pins_output(11, GPSPWS, 0);
    taskENTER_CRITICAL();
    gps.on = gps.answering = 0;
    gps.fix = gps.time_ok = gps.quality = gps.sats = gps.n_sat = 0;
    gps.fix_type = 1;
    gps.hdop_x10 = -1;
    gps.best_snr = 0;
    memset(gps.in_view, 0, sizeof gps.in_view);
    memset(gps.heard, 0, sizeof gps.heard);
    gps.cycle++;
    taskEXIT_CRITICAL();
    LOGI("switched off");
}

static void gps_task(void *arg)
{
    /* on or off as SETTINGS.BIN says (main.c tells, once the card is
     * read); on if nobody has told in 10 s */
    for (uint32_t t0 = now_ms(); want_on < 0 && now_ms() - t0 < 10000;)
        vTaskDelay(pdMS_TO_TICKS(50));
    if (want_on < 0)
        want_on = 1;
    for (;;) {
        if (want_on && !gps.on)
            start();
        if (!want_on && gps.on)
            stop();
        if (!gps.on) {
            request_pending = 0;
            if (stop_asked == 1)
                stop_asked = 0;
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (request_pending) {
            command(request);
            request_pending = 0;
        }
        if (stop_asked == 1) {
            command_wait("GSTP", 5000);
            command_wait("BUP", 5000);
            stop_asked = 0;
        }
        pump(50);
    }
}

static int task_started;

void gps_init(void)
{
    if (!task_started) {
        task_started = 1;
        xTaskCreate(gps_task, "gps", 1024, 0, 1, 0);
    }
}

void gps_set_on(int on)
{
    want_on = on != 0;
}

int gps_wanted(void)
{
    return want_on != 0;
}

/* the Maidenhead locator: fields of 20 x 10 degrees (A..R), squares of
 * 2 x 1 (0..9), subsquares of 5 x 2.5 minutes (a..x); longitude first */
void gps_grid(char *out)
{
    uint32_t lon, lat;

    if (!gps.fix) {
        out[0] = 0;
        return;
    }
    lon = (uint32_t)(gps.lon_e6 + 180000000);
    lat = (uint32_t)(gps.lat_e6 + 90000000);
    out[0] = (char)('A' + lon / 20000000);
    out[1] = (char)('A' + lat / 10000000);
    out[2] = (char)('0' + lon % 20000000 / 2000000);
    out[3] = (char)('0' + lat % 10000000 / 1000000);
    out[4] = (char)('a' + lon % 2000000 * 12 / 1000000);
    out[5] = (char)('a' + lat % 1000000 * 24 / 1000000);
    out[6] = 0;
}

int gps_request(const char *cmd)
{
    if (!task_started || !gps.on || request_pending)
        return -1;
    memcpy(request, cmd, sizeof request - 1);
    request[sizeof request - 1] = 0;
    request_pending = 1;
    return 0;
}

/* stock's power-off: GSTP and BUP, each answered, before the supply goes */
void gps_off_wait(uint32_t ms)
{
    if (!task_started || !gps.on)
        return;
    stop_asked = 1;
    for (uint32_t t0 = ticks(); stop_asked == 1 && ticks() - t0 < ms * TICKS_PER_MS;)
        vTaskDelay(pdMS_TO_TICKS(10));
}

/* the status bar's clock: the receiver's UTC while its RMC keeps coming */
int gps_utc_minutes(void)
{
    if (!gps.on || !gps.time_ok || now_ms() - gps.rmc_ms > 3000)
        return -1;
    return gps.hh * 60 + gps.mm;
}
