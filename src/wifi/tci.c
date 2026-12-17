/* TCI, receive only (tci.h): the WebSocket handshake and frames, TCI's
 * commands, and the receive audio in TCI's binary frames.
 *
 * Commands done: vfo, dds (receiver 0, channel 0), modulation, the audio
 * stream's settings and audio_start/audio_stop, rx_sensors_enable and
 * rx_smeter. trx and rx_enable are answered with what is so (receiving,
 * enabled) and a request for anything else is refused. Every other
 * command, the transmitting ones among them, gets "error:..." and changes
 * nothing; a binary frame from a client (TX audio) closes it.
 *
 * The audio comes at 16 kHz (the DSP's, as the web page has it) and goes
 * out at the client's audio_samplerate, 48 kHz unless it asks for 8, 12
 * or 24, by linear interpolation: exact at 48 kHz up to the 8 kHz the
 * source holds; at 8 and 12 kHz what is above 4 or 6 kHz folds back
 * (nothing in SSB or CW, some in FM and WFM). Samples are int16 or
 * float32, mono or the same in both channels. A client that cannot keep
 * up loses audio, never the connection: the stream jumps ahead and the
 * frame counter (the header's word 8, reserved in TCI) jumps with it.
 *
 * Ported from OpenHamShack-9700's TCI server (board/ic9700/tci.c, MIT),
 * which runs the same protocol over its own Ethernet stack. */
#include "lib.h"
#include "tci.h"

#define MAX_FRAME    512                /* a client's frame, at most */
#define HANDSHAKE_MS 3000               /* to send its request, after connecting */
#define IDLE_MS      60000              /* nothing at all, not even a pong: gone */
#define PING_MS      10000
#define LAG          8000               /* source samples behind (0.5 s): jump ahead */
#define FRAMES_POLL  8                  /* audio frames per client per tci_poll at most */
#define TEXT_ROOM    1024               /* out kept free of audio for text: a slow client
                                         * loses audio first, its connection only once it
                                         * has stopped reading altogether */

struct tci_stats tci_stats;
static const struct tci_ops *ops;

void tci_setup(const struct tci_ops *o)
{
    ops = o;
}

/* ----------------------------------------------------------- helpers */

static int same(const char *a, const char *b)       /* case ignored */
{
    while (*a && *b && (*a | 32) == (*b | 32))
        a++, b++;
    return !*a && !*b;
}

static int number(const char *s, uint32_t *v)
{
    uint32_t n = 0;

    if (!*s)
        return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || n > (UINT32_MAX - (uint32_t)(*s - '0')) / 10)
            return 0;
        n = n * 10 + (uint32_t)(*s - '0');
    }
    *v = n;
    return 1;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24;
}

/* room for @n more bytes in out, what was sent moved out of the way */
static int room(struct tci_client *c, unsigned n)
{
    if (c->out_off) {
        memmove(c->out, c->out + c->out_off, c->out_len - c->out_off);
        c->out_len -= c->out_off;
        c->out_off = 0;
    }
    return n <= TCI_OUT - c->out_len;
}

static void raw(struct tci_client *c, const void *p, unsigned n)
{
    memcpy(c->out + c->out_len, p, n);
    c->out_len += n;
}

/* one unmasked frame, whole or not at all; 0 if out has no room */
static int frame(struct tci_client *c, unsigned op, const void *p, unsigned n)
{
    uint8_t h[4] = { 0x80 | op, n < 126 ? n : 126, n >> 8, n };
    unsigned hn = n < 126 ? 2 : 4;

    if (!room(c, hn + n))
        return 0;
    raw(c, h, hn);
    raw(c, p, n);
    return 1;
}

/* text the client must have: no room means it has stopped reading */
static int text(struct tci_client *c, const char *s)
{
    return frame(c, 1, s, strlen(s));
}

static int refuse(struct tci_client *c)
{
    tci_stats.refused++;
    return text(c, "error:unsupported_or_receive_only;");
}

/* -------------------------------------------------- what the client is told */

static int state(struct tci_client *c)
{
    char s[144];

    ops->get(&c->told);
    format(s, sizeof s, "dds:0,%lu;vfo:0,0,%lu;modulation:0,%s;rx_enable:0,true;trx:0,false;",
           c->told.hz, c->told.hz, c->told.mode);
    return text(c, s);
}

static int meter(struct tci_client *c)
{
    struct tci_radio r;
    char s[80];
    int v, a;

    ops->get(&r);
    if (!r.meter_valid)
        return 1;
    v = r.dbm_x10;
    a = v < 0 ? -v : v;
    format(s, sizeof s, "rx_smeter:0,0,%s%d.%d;rx_sensors:0,%s%d.%d;",
           v < 0 ? "-" : "", a / 10, a % 10, v < 0 ? "-" : "", a / 10, a % 10);
    return text(c, s);
}

/* ----------------------------------------------------------- the handshake */

/* SHA-1 (FIPS 180-1) of the client's 24-character key and RFC 6455's GUID,
 * 60 bytes, in Base64: Sec-WebSocket-Accept */
static uint32_t rol(uint32_t v, unsigned k)
{
    return v << k | v >> (32 - k);
}

static void accept_key(const char *key, char out[29])
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t m[128] = { 0 }, d[20];
    uint32_t h[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };

    memcpy(m, key, 24);
    memcpy(m + 24, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
    m[60] = 0x80;
    m[126] = 480 >> 8, m[127] = 480 & 255;          /* the length: 60 bytes, in bits */
    for (int b = 0; b < 2; b++) {
        uint32_t w[80], A, B, C, D, E;

        for (int i = 0; i < 16; i++) {
            const uint8_t *p = m + b * 64 + i * 4;

            w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        }
        for (int i = 16; i < 80; i++)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        A = h[0], B = h[1], C = h[2], D = h[3], E = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k, t;

            if (i < 20)
                f = (B & C) | (~B & D), k = 0x5a827999;
            else if (i < 40)
                f = B ^ C ^ D, k = 0x6ed9eba1;
            else if (i < 60)
                f = (B & C) | (B & D) | (C & D), k = 0x8f1bbcdc;
            else
                f = B ^ C ^ D, k = 0xca62c1d6;
            t = rol(A, 5) + f + E + k + w[i];
            E = D, D = C, C = rol(B, 30), B = A, A = t;
        }
        h[0] += A, h[1] += B, h[2] += C, h[3] += D, h[4] += E;
    }
    for (int i = 0; i < 20; i++)
        d[i] = h[i / 4] >> (24 - (i % 4) * 8);
    for (int i = 0, j = 0; i < 20; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (uint32_t)d[i + 1] << 8 | (i + 2 < 20 ? d[i + 2] : 0);

        out[j++] = b64[v >> 18];
        out[j++] = b64[v >> 12 & 63];
        out[j++] = b64[v >> 6 & 63];
        out[j++] = i + 2 < 20 ? b64[v & 63] : '=';
    }
    out[28] = 0;
}

/* @want among the comma-separated words of @list ("keep-alive, Upgrade") */
static int has_token(char *list, const char *want)
{
    while (*list) {
        char *s = list, *e, *t, keep;
        int found;

        while (*s == ' ' || *s == '\t')
            s++;
        for (e = s; *e && *e != ','; e++)
            ;
        for (t = e; t > s && (t[-1] == ' ' || t[-1] == '\t'); t--)
            ;
        keep = *t;
        *t = 0;
        found = same(s, want);
        *t = keep;
        if (found)
            return 1;
        list = *e ? e + 1 : e;
    }
    return 0;
}

/* in[0..@end) is the request, up to its blank line: a WebSocket upgrade
 * (RFC 6455 4.2.1), answered 101 and TCI's first messages; 0 if it is not */
static int upgrade(struct tci_client *c, unsigned end)
{
    char *line = (char *)c->in, *next, key[25] = "", accept[29], s[400];
    unsigned have = 0;                  /* 1 Upgrade, 2 Connection, 4 version, 8 key */

    c->in[end - 2] = 0;                 /* the last header line's end */
    next = strchr(line, '\r');
    if (!next || strncmp(line, "GET /", 5) || next - line < 14 || strncmp(next - 9, " HTTP/1.1", 9))
        return 0;
    for (line = next + 2; *line; line = next + 2) {
        char *v;
        unsigned n;

        next = strchr(line, '\r');
        if (!next || next[1] != '\n')
            return 0;
        *next = 0;
        if (!(v = strchr(line, ':')))
            return 0;
        *v++ = 0;
        while (*v == ' ' || *v == '\t')
            v++;
        for (n = strlen(v); n && (v[n - 1] == ' ' || v[n - 1] == '\t');)
            v[--n] = 0;
        if (same(line, "Upgrade")) {
            if (have & 1 || !same(v, "websocket"))
                return 0;
            have |= 1;
        } else if (same(line, "Connection")) {
            if (!has_token(v, "upgrade"))
                return 0;
            have |= 2;
        } else if (same(line, "Sec-WebSocket-Version")) {
            if (have & 4 || !same(v, "13"))
                return 0;
            have |= 4;
        } else if (same(line, "Sec-WebSocket-Key")) {
            /* 16 bytes in Base64: 22 characters, the last with its low 4
             * bits 0, and "==" */
            if (have & 8 || n != 24 || v[22] != '=' || v[23] != '=' ||
                !strchr("AQgw", v[21]))
                return 0;
            for (int i = 0; i < 22; i++)
                if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", v[i]) ||
                    !v[i])
                    return 0;
            memcpy(key, v, 25);
            have |= 8;
        }
    }
    if (have != 15)
        return 0;
    accept_key(key, accept);
    format(s, sizeof s, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
           "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", accept);
    if (!room(c, strlen(s)))
        return 0;
    raw(c, s, strlen(s));
    c->open = 1;
    format(s, sizeof s, "protocol:Open705,2.1;device:%s;receive_only:true;trx_count:1;"
           "channels_count:1;vfo_limits:%lu,%lu;if_limits:0,0;modulations_list:%s;",
           ops->device, ops->hz_min, ops->hz_max, ops->modulations);
    if (!text(c, s) || !text(c, "audio_samplerate:48000;audio_stream_sample_type:float32;"
                         "audio_stream_channels:2;audio_stream_samples:2048;"))
        return 0;
    return state(c) && text(c, "ready;");
}

/* ----------------------------------------------------------- commands */

static int set_audio(struct tci_client *c, const char *name, int n, char **arg)
{
    char s[80];
    uint32_t v;

    if (same(name, "audio_samplerate")) {
        if (n == 1 && (!number(arg[0], &v) || (v != 8000 && v != 12000 && v != 24000 && v != 48000)))
            return refuse(c);
        if (n == 1)
            c->rate = v;
        format(s, sizeof s, "audio_samplerate:%d;", c->rate);
    } else if (same(name, "audio_stream_sample_type")) {
        if (n == 1 && !same(arg[0], "int16") && !same(arg[0], "float32"))
            return refuse(c);
        if (n == 1)
            c->format = same(arg[0], "int16") ? 0 : 3;
        format(s, sizeof s, "audio_stream_sample_type:%s;", c->format ? "float32" : "int16");
    } else if (same(name, "audio_stream_channels")) {
        if (n == 1 && (!number(arg[0], &v) || v < 1 || v > 2))
            return refuse(c);
        if (n == 1)
            c->channels = v;
        format(s, sizeof s, "audio_stream_channels:%d;", c->channels);
    } else {                            /* audio_stream_samples: all channels' */
        if (n == 1 && !number(arg[0], &v))
            return refuse(c);
        if (n == 1)
            c->samples = v < 100 ? 100 : v > 2048 ? 2048 : v;
        format(s, sizeof s, "audio_stream_samples:%d;", c->samples);
    }
    c->samples -= c->samples % c->channels;     /* whole frames of every channel */
    return text(c, s);
}

/* one command, lower case, without its ';' */
static int command(struct tci_client *c, char *s, uint32_t now)
{
    char *arg[5], *a;
    int n = 0, rx0;
    uint32_t v;

    for (char *p = s; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 32;
    if ((a = strchr(s, ':'))) {
        *a++ = 0;
        for (;;) {
            char *sep;

            if (n == 5 || !*a)
                return refuse(c);
            arg[n++] = a;
            if (!(sep = strchr(a, ',')))
                break;
            *sep = 0;
            a = sep + 1;
        }
    }
    rx0 = n && same(arg[0], "0");       /* the one receiver */

    if (same(s, "vfo") || same(s, "dds")) {             /* vfo:0,0[,HZ], dds:0[,HZ] */
        int at = same(s, "vfo") ? 2 : 1;

        if (!rx0 || (at == 2 && (n < 2 || !same(arg[1], "0"))) || (n != at && n != at + 1))
            return refuse(c);
        if (n == at + 1 && (!number(arg[at], &v) || !ops->tune(v)) && !refuse(c))
            return 0;
        return state(c);
    }
    if (same(s, "modulation")) {                        /* modulation:0[,NAME] */
        if (!rx0 || n > 2)
            return refuse(c);
        if (n == 2 && !ops->mode(arg[1]) && !refuse(c))
            return 0;
        return state(c);
    }
    if (same(s, "trx") || same(s, "rx_enable")) {       /* only as it is */
        int trx = same(s, "trx");

        if (!rx0 || n > (trx ? 3 : 2) || (n >= 2 && !same(arg[1], trx ? "false" : "true")))
            if (!refuse(c))
                return 0;
        return state(c);
    }
    if (same(s, "audio_start") || same(s, "audio_stop")) {
        if (!rx0 || n != 1)
            return refuse(c);
        c->audio = same(s, "audio_start");
        c->src = ops->audio_count() - 1;                /* from now */
        c->phase = 0;
        c->count = 0;
        return 1;
    }
    if (same(s, "audio_samplerate") || same(s, "audio_stream_sample_type") ||
        same(s, "audio_stream_channels") || same(s, "audio_stream_samples")) {
        if (n > 1)
            return refuse(c);
        return set_audio(c, s, n, arg);
    }
    if (same(s, "rx_sensors_enable")) {                 /* true|false[,MS] */
        if (n < 1 || n > 2 || (!same(arg[0], "true") && !same(arg[0], "false")) ||
            (n == 2 && !number(arg[1], &v)))
            return refuse(c);
        c->sensors = same(arg[0], "true");
        c->interval = n == 2 ? (v < 100 ? 100 : v > 5000 ? 5000 : v) : 200;
        c->meter_at = now;
        return 1;
    }
    if ((same(s, "rx_smeter") && rx0 && n <= 2 && (n == 1 || same(arg[1], "0"))) ||
        (same(s, "rx_sensors") && rx0 && n == 1))
        return meter(c);
    return refuse(c);                   /* tune, drive, iq_start, cw_*, ... */
}

/* a text message's bytes: commands end with ';' */
static int commands(struct tci_client *c, const uint8_t *p, unsigned n, uint32_t now)
{
    for (unsigned i = 0; i < n; i++) {
        if (p[i] == ';') {
            c->cmd[c->cmd_len] = 0;
            if (c->cmd_len && !command(c, c->cmd, now))
                return 0;
            c->cmd_len = 0;
        } else if (p[i] < 32 || p[i] > 126 || c->cmd_len + 1 >= TCI_CMD) {
            return 0;
        } else {
            c->cmd[c->cmd_len++] = p[i];
        }
    }
    return 1;
}

/* ----------------------------------------------------------- frames in */

/* the handshake, then each whole frame in in[]; 0: close */
static int take(struct tci_client *c, uint32_t now)
{
    if (!c->open) {
        unsigned end = 0;

        for (unsigned i = 3; i < c->in_len && !end; i++)
            if (!memcmp(c->in + i - 3, "\r\n\r\n", 4))
                end = i + 1;
        if (!end)
            return c->in_len < TCI_IN;  /* more to come, or too long */
        if (!upgrade(c, end))
            return 0;
        memmove(c->in, c->in + end, c->in_len - end);
        c->in_len -= end;
    }
    while (c->in_len >= 2) {
        uint8_t *p = c->in, *data;
        unsigned op = p[0] & 15, fin = p[0] & 0x80, n = p[1] & 127, h = 2;

        /* no extensions, masked as a client's must be, no 64-bit length */
        if ((p[0] & 0x70) || !(p[1] & 0x80) || n == 127)
            return 0;
        if (n == 126) {
            if (c->in_len < 4)
                return 1;
            n = p[2] << 8 | p[3];
            h = 4;
        }
        if (n > MAX_FRAME || ((op & 8) && (!fin || n > 125)))
            return 0;
        if (c->in_len < h + 4 + n)
            return 1;
        data = p + h + 4;
        for (unsigned i = 0; i < n; i++)
            data[i] ^= p[h + i % 4];
        if (op == 8) {                  /* close: the same back, then gone */
            frame(c, 8, data, n < 2 ? n : 2);
            c->closed = 1;
            return 0;
        } else if (op == 9) {
            if (!frame(c, 10, data, n))
                return 0;
        } else if (op == 0 || op == 1) {
            if ((op == 1) == c->fragmented)
                return 0;               /* a continuation without a start, or the reverse */
            c->fragmented = !fin;
            if (!commands(c, data, n, now))
                return 0;
        } else if (op != 10) {          /* binary (TX audio) or unknown */
            tci_stats.refused++;
            return 0;
        }
        memmove(c->in, c->in + h + 4 + n, c->in_len - (h + 4 + n));
        c->in_len -= h + 4 + n;
    }
    return 1;
}

void tci_start(struct tci_client *c, uint32_t now)
{
    memset(c, 0, sizeof *c);
    c->active = 1;
    c->started = c->heard = c->meter_at = now;
    c->ping_at = now + PING_MS;
    c->format = 3;                      /* TCI's defaults: float32, stereo, 2048, 48 kHz */
    c->channels = 2;
    c->samples = 2048;
    c->rate = 48000;
    c->sensors = 1;
    c->interval = 200;
}

int tci_input(struct tci_client *c, const uint8_t *p, unsigned n, uint32_t now)
{
    c->heard = now;
    while (n) {
        unsigned k = TCI_IN - c->in_len;

        if (k > n)
            k = n;
        memcpy(c->in + c->in_len, p, k);
        c->in_len += k;
        c->in[c->in_len] = 0;
        p += k, n -= k;
        if (!take(c, now) || (n && c->in_len == TCI_IN)) {
            if (!c->closed)
                tci_stats.dropped++;    /* not TCI, or too long: a fault */
            return 0;
        }
    }
    return 1;
}

/* ----------------------------------------------------------- the audio */

/* a sample in [-32768, 32767] as a float32 in [-1, 1), from its bits: no
 * floating point in the Wi-Fi task. Each is a multiple of 2^-15, exact. */
static uint32_t as_float(int v)
{
    unsigned m = v < 0 ? -v : v, e;

    if (!m)
        return 0;
    e = 31 - __builtin_clz(m);          /* m = 1.f x 2^e, the value m x 2^-15 */
    return (v < 0 ? 0x80000000u : 0) | (e + 127 - 15) << 23 | ((m << (23 - e)) & 0x7fffff);
}

/* one frame of audio if the source has it and out has room; 1 if one went */
static int audio_frame(struct tci_client *c)
{
    static uint8_t f[64 + 2048 * 4];
    uint32_t head = ops->audio_count();
    unsigned frames = c->samples / c->channels, bytes = c->format ? 4 : 2, n = 64 + c->samples * bytes;
    /* source samples this frame reaches: the last one and the one after it */
    uint32_t need = (uint32_t)(((uint64_t)frames * TCI_AUDIO_RATE + c->phase) / c->rate) + 2;

    if (head - c->src > LAG + need) {   /* behind: on from just before now */
        uint32_t left_out = head - need - c->src;

        /* the count goes on by the frames left out, at least one: the
         * client can put silence of the same length in their place */
        c->count += 1 + (uint32_t)((uint64_t)left_out * c->rate / TCI_AUDIO_RATE / frames);
        c->src = head - need;
        c->phase = 0;
        tci_stats.skips++;
    }
    if (head - c->src < need || !room(c, 4 + n + TEXT_ROOM))
        return 0;
    memset(f, 0, 64);
    put32(f + 0, 0);                    /* the receiver */
    put32(f + 4, c->rate);
    put32(f + 8, c->format);            /* 0 int16, 3 float32 */
    put32(f + 20, c->samples);          /* every channel's */
    put32(f + 24, 1);                   /* RX audio */
    put32(f + 28, c->channels);
    put32(f + 32, c->count++);          /* reserved in TCI: ours, the frame's number */
    for (unsigned i = 0, at = 64; i < frames; i++) {
        int a = ops->audio_at(c->src), b = ops->audio_at(c->src + 1);
        /* the weight of b in Q15: (b - a) x w stays within 31 bits */
        int w = (int)((c->phase << 15) / (uint32_t)c->rate);
        int v = a + ((b - a) * w >> 15);

        for (int ch = 0; ch < c->channels; ch++, at += bytes)
            if (bytes == 2)
                f[at] = v, f[at + 1] = (uint16_t)v >> 8;
            else
                put32(f + at, as_float(v));
        c->phase += TCI_AUDIO_RATE;     /* exact: no drift against the source */
        while (c->phase >= (uint32_t)c->rate)
            c->phase -= c->rate, c->src++;
    }
    frame(c, 2, f, n);
    tci_stats.packets++;
    return 1;
}

int tci_poll(struct tci_client *c, uint32_t now)
{
    struct tci_radio r;
    int ok = 1;

    if (!c->open)
        return now - c->started < HANDSHAKE_MS;
    if (now - c->heard > IDLE_MS)
        return 0;
    ops->get(&r);
    if (r.hz != c->told.hz || strcmp(r.mode, c->told.mode))
        ok = state(c);                  /* tuned or switched on the radio, or by another */
    if (ok && (int32_t)(now - c->ping_at) >= 0) {
        ok = frame(c, 9, "705", 3);
        c->ping_at = now + PING_MS;
    }
    if (ok && c->sensors && (int32_t)(now - c->meter_at) >= 0) {
        ok = meter(c);
        c->meter_at = now + c->interval;
    }
    for (int i = 0; ok && c->audio && i < FRAMES_POLL && audio_frame(c); i++)
        ;
    if (!ok)
        tci_stats.dropped++;            /* its text would not fit: it stopped reading */
    return ok;
}
