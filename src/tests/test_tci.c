/* tci.c: the WebSocket handshake, TCI's commands (the transmitting ones
 * refused), the receive audio's frames, a client that stops reading */
#include "host.h"
#include "lib.h"
#include "../wifi/tci.c"

/* where @n first is in @h, or 0 (strstr: the C library's string.h does
 * not go with lib.h's names) */
static char *find(const char *h, const char *n)
{
    for (; *h; h++)
        if (!strncmp(h, n, strlen(n)))
            return (char *)h;
    return 0;
}

/* ------------------------------------------------------- a radio */

static struct tci_radio radio = { 145500000, "nfm", -735, 1 };
static uint32_t tuned, tunes, modes;
static char moded[16];
static uint32_t produced;               /* audio samples so far */

static void get(struct tci_radio *r) { *r = radio; }
/* a ramp, 30 a sample, from -15000 again every 1000 */
static int16_t sample(uint32_t i) { return (int16_t)(i % 1000 * 30 - 15000); }
static uint32_t count(void) { return produced; }

static int tune(uint32_t hz)
{
    tunes++;
    if (hz < 30000 || hz > 470000000)
        return 0;
    tuned = hz;
    radio.hz = hz;                      /* a quick radio: tuned before the answer */
    return 1;
}

static int mode(const char *name)
{
    static const char *const names[] = { "am", "lsb", "usb", "cw", "nfm", "wfm" };

    modes++;
    for (int i = 0; i < 6; i++)
        if (!strcmp(name, names[i])) {
            format(moded, sizeof moded, "%s", name);
            radio.mode = names[i];
            return 1;
        }
    return 0;
}

static const struct tci_ops radio_ops = {
    get, tune, mode, count, sample, "IC-705", "AM,LSB,USB,CW,NFM,WFM", 30000, 470000000,
};

/* ------------------------------------------------------- a client */

static struct tci_client cl;
static uint32_t now = 1000;

static int send_text(struct tci_client *c, int op, int fin, const char *s, unsigned n)
{
    uint8_t f[600];
    const uint8_t mask[4] = { 0x12, 0x34, 0x56, 0x78 };
    unsigned h = 2;

    f[0] = (fin ? 0x80 : 0) | op;
    if (n < 126) {
        f[1] = 0x80 | n;
    } else {
        f[1] = 0x80 | 126, f[2] = n >> 8, f[3] = n;
        h = 4;
    }
    memcpy(f + h, mask, 4);
    for (unsigned i = 0; i < n; i++)
        f[h + 4 + i] = s[i] ^ mask[i % 4];
    return tci_input(c, f, h + 4 + n, now);
}

static int say_tci(const char *s)
{
    return send_text(&cl, 1, 1, s, strlen(s));
}

/* what the radio sent since the last look: its text frames, joined, in
 * @text; its binary frames' count, the last in @bin (@bin_n bytes) */
static char text_out[4096];
static uint8_t bin[9000];
static unsigned bin_n, bins, pongs;

static void look(struct tci_client *c)
{
    unsigned at = c->out_off, len = 0;

    text_out[0] = 0;
    bins = pongs = 0;
    if (c->out_len > at && !memcmp(c->out + at, "HTTP/1.1 ", 9)) {
        char *end = find((char *)c->out + at, "\r\n\r\n");

        at = (unsigned)(end + 4 - (char *)c->out);
    }
    while (at + 2 <= c->out_len) {
        unsigned op = c->out[at] & 15, n = c->out[at + 1] & 127, h = 2;

        if (n == 126)
            n = c->out[at + 2] << 8 | c->out[at + 3], h = 4;
        if (op == 1 && len + n < sizeof text_out) {
            memcpy(text_out + len, c->out + at + h, n);
            text_out[len += n] = 0;
        } else if (op == 2) {
            memcpy(bin, c->out + at + h, n);
            bin_n = n;
            bins++;
        } else if (op == 10) {
            pongs++;
        }
        at += h + n;
    }
    c->out_off = c->out_len;            /* the socket took it all */
}

static const char request[] =
    "GET / HTTP/1.1\r\nHost: 192.168.1.50:40001\r\nUpgrade: websocket\r\n"
    "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
    "Sec-WebSocket-Version: 13\r\n\r\n";

static void connect(void)
{
    tci_start(&cl, now);
    CHECK(tci_input(&cl, (const uint8_t *)request, sizeof request - 1, now));
    CHECK(cl.open);
}

static uint32_t word(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void test_handshake(void)
{
    char bad[sizeof request + 8];

    tci_start(&cl, now);
    for (unsigned i = 0; i < sizeof request - 1; i++)     /* a byte at a time */
        CHECK(tci_input(&cl, (const uint8_t *)request + i, 1, now));
    CHECK(cl.open);
    /* RFC 6455's own example of the key and its answer */
    CHECK(find((char *)cl.out, "HTTP/1.1 101 Switching Protocols\r\n") == (char *)cl.out);
    CHECK(find((char *)cl.out, "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n") != 0);
    look(&cl);
    CHECK(find(text_out, "protocol:Open705,2.1;device:IC-705;receive_only:true;") == text_out);
    CHECK(find(text_out, "vfo_limits:30000,470000000;") != 0);
    CHECK(find(text_out, "modulations_list:AM,LSB,USB,CW,NFM,WFM;") != 0);
    CHECK(find(text_out, "vfo:0,0,145500000;modulation:0,nfm;rx_enable:0,true;trx:0,false;") != 0);
    CHECK(find(text_out, "ready;") != 0);

    /* not a WebSocket upgrade, or not one this speaks: closed */
    static const char *const swap[][2] = {
        { "Sec-WebSocket-Version: 13", "Sec-WebSocket-Version: 12" },
        { "Upgrade: websocket", "Upgrade: websockex" },
        { "dGhlIHNhbXBsZSBub25jZQ==", "dGhlIHNhbXBsZSBub25jZR==" },  /* pad bits set */
        { "Connection: keep-alive, Upgrade", "Connection: keep-alive, Upgrayd" },
        { "GET / HTTP/1.1", "GET / HTTP/1.0" },
    };
    for (unsigned i = 0; i < sizeof swap / sizeof swap[0]; i++) {
        char *at;

        format(bad, sizeof bad, "%s", request);
        at = find(bad, swap[i][0]);
        memcpy(at, swap[i][1], strlen(swap[i][1]));
        tci_start(&cl, now);
        CHECK(!tci_input(&cl, (const uint8_t *)bad, strlen(bad), now));
        CHECK(!cl.open);
    }
    /* a request that never ends: given up on */
    tci_start(&cl, now);
    CHECK(tci_poll(&cl, now + 2999));
    CHECK(!tci_poll(&cl, now + 3001));
}

static void test_commands(void)
{
    connect();
    look(&cl);

    CHECK(say_tci("VFO:0,0,14074000;"));                /* case ignored */
    CHECK_EQ(tuned, 14074000);
    radio.hz = tuned;
    look(&cl);
    CHECK(find(text_out, "vfo:0,0,14074000;") != 0);
    CHECK(!find(text_out, "error"));

    tunes = 0;
    CHECK(say_tci("dds:0,1;"));                         /* the radio cannot */
    CHECK_EQ(tunes, 1);
    look(&cl);
    CHECK(find(text_out, "error:") == text_out);
    CHECK(find(text_out, "dds:0,14074000;") != 0);    /* and where it is */

    CHECK(say_tci("modulation:0,usb;"));
    CHECK_STR(moded, "usb");
    look(&cl);
    CHECK(find(text_out, "modulation:0,usb;") != 0);
    CHECK(say_tci("modulation:0,dsb;"));
    look(&cl);
    CHECK(find(text_out, "error:") == text_out);

    /* the other receiver, or a frequency that is not a number: nothing asked */
    tunes = modes = 0;
    CHECK(say_tci("vfo:1,0,7074000;vfo:0,1,7074000;vfo:0,0,7O74000;modulation:1,lsb;"));
    CHECK_EQ(tunes, 0);
    CHECK_EQ(modes, 0);
    CHECK_EQ(tuned, 14074000);

    /* receive only: everything that would transmit is refused, and asks
     * nothing of the radio */
    static const char *const tx[] = {
        "trx:0,true;", "trx:0,true,tci;", "tune:0,true;", "drive:0,50;", "tune_drive:0,50;",
        "cw_macros:0,CQ;", "cw_msg:0,CQ;", "iq_start:0;", "tx_enable:0,true;", "rx_enable:0,false;",
        "split_enable:0,true;", "spot:DL1ABC,cw,14020000,255,hi;",
    };
    for (unsigned i = 0; i < sizeof tx / sizeof tx[0]; i++) {
        unsigned before = tci_stats.refused;

        tunes = modes = 0;
        CHECK(say_tci(tx[i]));
        look(&cl);
        CHECK(find(text_out, "error:") == text_out);
        CHECK_EQ(tci_stats.refused, before + 1);
        CHECK_EQ(tunes + modes, 0);
    }
    CHECK(say_tci("trx:0,false;"));                     /* as it is: answered, not refused */
    look(&cl);
    CHECK(!find(text_out, "error"));
    CHECK(find(text_out, "trx:0,false;") != 0);

    /* a message in two frames, and a command across them */
    CHECK(send_text(&cl, 1, 0, "vfo:0,0,7", 9));
    CHECK(send_text(&cl, 0, 1, "074000;", 7));
    CHECK_EQ(tuned, 7074000);
    radio.hz = tuned;
    look(&cl);

    /* the S-meter: asked, and every 200 ms by itself */
    CHECK(say_tci("rx_smeter:0,0;"));
    look(&cl);
    CHECK_STR(text_out, "rx_smeter:0,0,-73.5;rx_sensors:0,-73.5;");
    now += 1000;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK(find(text_out, "rx_smeter:0,0,-73.5;") != 0);
    CHECK(say_tci("rx_sensors_enable:false;"));
    now += 1000;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK(!find(text_out, "rx_smeter"));

    /* tuned on the radio: told without asking */
    radio.hz = 145500000;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK(find(text_out, "vfo:0,0,145500000;") != 0);
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK_STR(text_out, "");

    /* ping: pong, the same */
    CHECK(send_text(&cl, 9, 1, "hi", 2));
    look(&cl);
    CHECK_EQ(pongs, 1);

    /* a binary frame (TX audio) closes it, a fault */
    unsigned dropped = tci_stats.dropped;
    CHECK(!send_text(&cl, 2, 1, "\0\0\0\0", 4));
    CHECK_EQ(tci_stats.dropped, dropped + 1);
    /* so does an unmasked frame */
    connect();
    CHECK(!tci_input(&cl, (const uint8_t *)"\x81\x05hello", 7, now));
    /* a close frame: answered, and not a fault */
    connect();
    dropped = tci_stats.dropped;
    CHECK(!send_text(&cl, 8, 1, "\x03\xe8", 2));
    CHECK_EQ(tci_stats.dropped, dropped);
}

/* float32 from its bits, for the check */
static float as_host_float(uint32_t bits)
{
    float f;

    memcpy(&f, &bits, 4);
    return f;
}

static void test_audio(void)
{
    connect();
    look(&cl);
    CHECK(say_tci("audio_stream_sample_type:int16;audio_stream_channels:1;audio_stream_samples:300;"));
    look(&cl);
    CHECK_STR(text_out, "audio_stream_sample_type:int16;audio_stream_channels:1;audio_stream_samples:300;");
    CHECK(say_tci("audio_samplerate:44100;"));          /* not one of TCI's */
    look(&cl);
    CHECK(find(text_out, "error:") == text_out);

    produced = 100200;
    CHECK(say_tci("audio_start:0;"));
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK_EQ(bins, 0);                  /* 300 samples at 48 kHz: 100 to come at 16 kHz */
    produced += 101;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK_EQ(bins, 1);
    CHECK_EQ(bin_n, 64 + 300 * 2);
    CHECK_EQ(word(bin + 4), 48000);
    CHECK_EQ(word(bin + 8), 0);         /* int16 */
    CHECK_EQ(word(bin + 20), 300);
    CHECK_EQ(word(bin + 24), 1);        /* RX audio */
    CHECK_EQ(word(bin + 28), 1);
    CHECK_EQ(word(bin + 32), 0);        /* the first */
    /* three to a source sample, a third of the way each: the ramp's 30 a
     * sample is 0, 9, 19 (Q15 weights, rounded down) */
    for (int i = 0; i < 300; i++) {
        int16_t v = (int16_t)(bin[64 + 2 * i] | bin[65 + 2 * i] << 8);
        int16_t want = sample(100199 + i / 3) + (i % 3 == 0 ? 0 : i % 3 == 1 ? 9 : 19);

        if (v != want) {
            CHECK_EQ(v, want);
            break;
        }
    }

    /* 12 kHz stereo float32: four source samples for three, both channels the same */
    CHECK(say_tci("audio_samplerate:12000;audio_stream_sample_type:float32;audio_stream_channels:2;"
                  "audio_stream_samples:200;"));
    look(&cl);
    produced += 200;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK(bins >= 1);
    CHECK_EQ(bin_n, 64 + 200 * 4);
    CHECK_EQ(word(bin + 4), 12000);
    CHECK_EQ(word(bin + 8), 3);
    CHECK_EQ(word(bin + 28), 2);
    for (int i = 0; i < 100; i++) {
        float l = as_host_float(word(bin + 64 + 8 * i)), r = as_host_float(word(bin + 68 + 8 * i));

        if (l != r || l < -1.0f || l >= 1.0f) {
            CHECK(l == r && l >= -1.0f && l < 1.0f);
            break;
        }
    }
    /* each float is the int16 / 32768, exactly; the ends too */
    CHECK(as_float(0) == 0);
    CHECK(as_host_float(as_float(-32768)) == -1.0f);
    CHECK(as_host_float(as_float(32767)) == 32767.0f / 32768);
    CHECK(as_host_float(as_float(-1)) == -1.0f / 32768);
    CHECK(as_host_float(as_float(12345)) == 12345.0f / 32768);

    /* behind by more than half a second: ahead to now, and the count goes
     * on by as many frames as were left out, so a client can fill the gap
     * with silence of the right length */
    uint32_t n = word(bin + 32), skips = tci_stats.skips, from = cl.src, gap, want;

    produced += 20000;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK_EQ(tci_stats.skips, skips + 1);
    CHECK(bins >= 1);
    CHECK(produced - cl.src < 1000);
    gap = word(bin + 32) - (bins - 1) - n - 1;          /* frame numbers left out */
    /* the source samples skipped, as 100-sample frames at 12 kHz */
    want = (cl.src - from - (uint32_t)bins * 400 / 3) * 3 / 4 / 100;
    CHECK(gap + 1 >= want && gap <= want + 1);

    CHECK(say_tci("audio_stop:0;"));
    produced += 1000;
    CHECK(tci_poll(&cl, now));
    look(&cl);
    CHECK_EQ(bins, 0);
}

/* a client that stops reading: the audio waits, and once even a text
 * would not fit, it is closed */
static void test_stalled(void)
{
    int closed_at = -1;
    unsigned dropped = tci_stats.dropped;

    connect();
    look(&cl);
    CHECK(say_tci("audio_stream_sample_type:int16;audio_stream_channels:1;"
                  "audio_stream_samples:100;audio_start:0;"));
    /* the socket takes nothing; the radio is tuned each time, which every
     * client must be told */
    for (int i = 0; i < 1000 && closed_at < 0; i++) {
        produced += 1000;
        radio.hz = 7000000 + i;
        if (!tci_poll(&cl, now))
            closed_at = i;
        CHECK(cl.out_len <= TCI_OUT);
    }
    CHECK(closed_at > 10);              /* the audio waited first */
    CHECK_EQ(tci_stats.dropped, dropped + 1);
}

int main(void)
{
    tci_setup(&radio_ops);
    test_handshake();
    test_commands();
    test_audio();
    test_stalled();
    return check_done("test_tci");
}
