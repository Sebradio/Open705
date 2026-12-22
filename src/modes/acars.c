/* ACARS VHF AM-MSK 2400 bps (ARINC 618) demodulator & decoder (acars.h).
 *
 * Runs inside voc_task (with VFP enabled) on 24 kHz AM envelope audio from
 * src/dsp/armlink.c (RX_ACARS).
 *
 * Physical layer:
 *   - 2400 bps Continuous-Phase MSK (1200 Hz / 2400 Hz, carrier 1800 Hz)
 *   - Coherent 1800 Hz quadrature mixer + half-cosine matched filter + Costas PLL
 *     (classic ARINC 618 MSK demodulation at 24 kHz = 10 samples/bit)
 *   - Frame sync: '+' (0x2B), '*' (0x2A), SYN (0x16), SYN (0x16), SOH (0x01)
 *   - 7-bit ASCII + odd parity (MSB) per byte, LSB-first on air
 *   - 16-bit Kermit/CCITT BCS CRC (poly 0x8408, init 0) over mode..ETX/ETB
 *   - Single-bit error correction using parity-bad byte location + CRC check */
#include <stddef.h>
#include "FreeRTOS.h"
#include "task.h"
#include "dsp_math.h"
#include "vmath.h"
#include "lib.h"
#include "modes.h"
#include "radio.h"
#include "acars.h"

#define ACARS_FS     24000
#define FLEN         ((ACARS_FS / 1200) + 1)    /* 21 samples (10.5 ms? no: 20+1 = 2 bits) */
#define MFLTOVER     8
#define FLENO        (FLEN * MFLTOVER + 1)
#define PI_F         3.14159265358979f
#define TWO_PI_F     (2.0f * PI_F)

#define PLLG         0.0038f
#define PLLC         0.52f

#define ACARS_FRAME_MAX 260

struct acars_stats acars_stats;
volatile int acars_audio_mon;

static struct acars_msg   msgs[ACARS_MAX_MSGS];
static int                msg_n;
static struct acars_craft crafts[ACARS_MAX_CRAFT];
static int                craft_n;
static volatile uint32_t  seq_no;

/* Audio monitor decimation (24 kHz -> 8 kHz for voc_cmd.c speaker playback) */
static int mon_dec;

/* MSK demodulator state */
static float h_flt[FLENO];
static int   h_ready;
static float in_i[FLEN], in_q[FLEN];
static int   in_idx;
static float msk_phi, msk_clk, msk_df, msk_env;
static float bp_x1, bp_x2, bp_y1, bp_y2; /* 1800 Hz Q=1.0 audio bandpass @ 24 kHz */
static int   msk_s;
static uint8_t outbits;
static int   nbits;

/* ARINC 618 frame state machine */
enum { ST_WSYN1, ST_WSYN2, ST_WSOH, ST_BODY, ST_CRC1, ST_CRC2 };
static int     fstate;
static int     bit_inv;                 /* 180-deg Costas phase ambiguity flag */
static uint8_t fbuf[ACARS_FRAME_MAX];
static int     flen;
static int     parity_err_pos;          /* -1 none, >=0 single error index, -2 multiple */
static uint8_t crc_rx[2];

static uint32_t now_ms(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static void init_matched_filter(void)
{
    if (h_ready)
        return;
    for (int i = 0; i < FLENO; i++) {
        float a = TWO_PI_F * 600.0f / (float)ACARS_FS / (float)MFLTOVER
                  * (float)(i - (FLENO - 1) / 2);
        float c = vm_cos(a);
        h_flt[i] = c > 0.0f ? c : 0.0f;
    }
    h_ready = 1;
}

/* ARINC 618 odd parity check: returns 1 if odd number of 1-bits (valid) */
static int odd_parity(uint8_t b)
{
    b ^= b >> 4;
    b ^= b >> 2;
    b ^= b >> 1;
    return b & 1;
}

/* ARINC 618 BCS: CRC-16-CCITT LSB-first (poly 0x8408, init 0x0000) */
static uint16_t acars_crc16(const uint8_t *buf, int len)
{
    uint16_t crc = 0;

    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1)
                crc = (uint16_t)((crc >> 1) ^ 0x8408u);
            else
                crc >>= 1;
        }
    }
    return crc;
}

/* ------------------------------------------------------------ position extraction */

static int is_dig(char c) { return c >= '0' && c <= '9'; }

/* Parse decimal degrees (e.g. "47.470" or "47282" -> 47.470) into micro-degrees */
static int parse_coord_num(const char *s, int max_deg_digits, int32_t *out_e6, int *consumed)
{
    int i = 0, deg = 0, n_int = 0;
    int32_t frac_e6 = 0;

    while (is_dig(s[i]) && n_int < 8) {
        i++;
        n_int++;
    }
    if (s[i] == '.' && n_int >= 1 && n_int <= max_deg_digits) {
        /* Decimal degrees: DD.dddd or DDD.dddd */
        for (int k = 0; k < n_int; k++)
            deg = deg * 10 + (s[k] - '0');
        i++;
        int scale = 100000;
        int n_frac = 0;
        while (is_dig(s[i]) && scale >= 1) {
            frac_e6 += (s[i] - '0') * scale;
            scale /= 10;
            i++;
            n_frac++;
        }
        if (n_frac == 0)
            return 0;
        *out_e6 = (int32_t)deg * 1000000 + frac_e6;
        *consumed = i;
        return 1;
    }
    /* Packed decimal degrees (ACARS POSN47470E000550 = 47.470N 000.550E, 5/6 digits) */
    if (n_int == max_deg_digits + 3) {
        for (int k = 0; k < max_deg_digits; k++)
            deg = deg * 10 + (s[k] - '0');
        int thous = (s[max_deg_digits] - '0') * 100 +
                    (s[max_deg_digits + 1] - '0') * 10 +
                    (s[max_deg_digits + 2] - '0');
        *out_e6 = (int32_t)deg * 1000000 + thous * 1000;
        *consumed = n_int;
        return 1;
    }
    /* DDMM or DDMMm (degrees + minutes): 4..5 digits for lat, 5..6 for lon */
    if (n_int == max_deg_digits + 2) {
        for (int k = 0; k < max_deg_digits; k++)
            deg = deg * 10 + (s[k] - '0');
        int min = (s[max_deg_digits] - '0') * 10 + (s[max_deg_digits + 1] - '0');
        if (min >= 60)
            return 0;
        *out_e6 = (int32_t)deg * 1000000 + (int32_t)min * 1000000 / 60;
        *consumed = n_int;
        return 1;
    }
    return 0;
}

/* Scan ACARS text for common position patterns like "N47.470 E000.550",
 * "N47470E000550", "N4851E00221", "47.47N/000.55E" */
static int extract_pos(const char *txt, int32_t *lat_e6, int32_t *lon_e6)
{
    for (int i = 0; txt[i]; i++) {
        if ((txt[i] == 'N' || txt[i] == 'S') && is_dig(txt[i + 1])) {
            int32_t la = 0, lo = 0;
            int c1 = 0, c2 = 0;
            if (!parse_coord_num(txt + i + 1, 2, &la, &c1))
                continue;
            if (la > 90000000)
                continue;
            if (txt[i] == 'S')
                la = -la;
            int j = i + 1 + c1;
            while (txt[j] == ' ' || txt[j] == '/' || txt[j] == ',')
                j++;
            if (txt[j] != 'E' && txt[j] != 'W')
                continue;
            if (!parse_coord_num(txt + j + 1, 3, &lo, &c2)) {
                if (!parse_coord_num(txt + j + 1, 2, &lo, &c2))
                    continue;
            }
            if (lo > 180000000)
                continue;
            if (txt[j] == 'W')
                lo = -lo;
            *lat_e6 = la;
            *lon_e6 = lo;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------ storage */

static int str_eq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static void store_msg_and_craft(const struct acars_msg *m)
{
    char key[12];

    if (m->reg[0])
        format(key, sizeof key, "%s", m->reg);
    else if (m->icao)
        format(key, sizeof key, "%06lX", (unsigned long)(m->icao & 0xFFFFFFu));
    else
        format(key, sizeof key, "???");

    taskENTER_CRITICAL();
    /* Push newest message to front */
    if (msg_n < ACARS_MAX_MSGS)
        msg_n++;
    for (int i = msg_n - 1; i > 0; i--)
        msgs[i] = msgs[i - 1];
    msgs[0] = *m;

    /* Update or insert aircraft record */
    int found = -1;
    for (int i = 0; i < craft_n; i++) {
        if ((m->icao && crafts[i].icao == m->icao) ||
            (m->reg[0] && str_eq(crafts[i].id, key))) {
            found = i;
            break;
        }
    }
    struct acars_craft c;
    if (found >= 0) {
        c = crafts[found];
        for (int i = found; i > 0; i--)
            crafts[i] = crafts[i - 1];
    } else {
        memset(&c, 0, sizeof c);
        if (craft_n < ACARS_MAX_CRAFT)
            craft_n++;
        for (int i = craft_n - 1; i > 0; i--)
            crafts[i] = crafts[i - 1];
    }
    c.src = m->src;
    if (m->reg[0])
        format(c.id, sizeof c.id, "%s", m->reg);
    else if (!c.id[0])
        format(c.id, sizeof c.id, "%s", key);
    if (m->flight[0])
        format(c.flight, sizeof c.flight, "%s", m->flight);
    if (m->icao)
        c.icao = m->icao;
    if (m->has_pos) {
        c.has_pos = 1;
        c.lat_e6 = m->lat_e6;
        c.lon_e6 = m->lon_e6;
    }
    format(c.last_label, sizeof c.last_label, "%s", m->label);
    format(c.last_text, sizeof c.last_text, "%s", m->text);
    c.tick_ms = m->tick_ms;
    c.rx_count++;
    crafts[0] = c;
    seq_no++;
    taskEXIT_CRITICAL();
}

/* Parse a verified ARINC 618 payload starting at `mode` byte (after SOH 0x01)
 * up to and excluding ETX/ETB. Bytes may still have MSB parity bit set. */
static void parse_arinc618(uint8_t src, uint32_t icao, const uint8_t *raw, int len)
{
    if (len < 13)
        return;

    struct acars_msg m;
    memset(&m, 0, sizeof m);
    m.src = src;
    m.icao = icao;
    m.tick_ms = now_ms();
    m.mode = (char)(raw[0] & 0x7F);

    /* Bytes 1..7: 7-char aircraft registration (strip leading '.' or spaces) */
    int rp = 0;
    for (int i = 1; i <= 7; i++) {
        char c = (char)(raw[i] & 0x7F);
        if (rp == 0 && (c == '.' || c == ' '))
            continue;
        if (c >= 32 && c < 127 && rp < 9)
            m.reg[rp++] = c;
    }
    while (rp > 0 && m.reg[rp - 1] == ' ')
        m.reg[--rp] = 0;

    /* Byte 8: ACK/NAK, Bytes 9..10: 2-char label, Byte 11: block id */
    char l0 = (char)(raw[9] & 0x7F), l1 = (char)(raw[10] & 0x7F);
    m.label[0] = (l0 >= 32 && l0 < 127) ? l0 : '?';
    m.label[1] = (l1 >= 32 && l1 < 127) ? l1 : '?';
    m.label[2] = 0;

    /* Byte 12: STX (0x02) if text follows */
    int pos = 12;
    if (pos < len && (raw[pos] & 0x7F) == 0x02) {
        pos++;
        /* Downlink blocks (mode '2' or block_id '0'..'9') start with 4-char seq + 6-char flight */
        uint8_t bid = raw[11] & 0x7F;
        if (bid >= '0' && bid <= '9' && pos + 10 <= len) {
            /* Skip 4-char msg sequence number, extract 6-char flight ID */
            int fp = 0;
            for (int i = pos + 4; i < pos + 10; i++) {
                char c = (char)(raw[i] & 0x7F);
                if (c != ' ' && c >= 32 && c < 127 && fp < 9)
                    m.flight[fp++] = c;
            }
            pos += 10;
        }
        /* Copy printable message text */
        int tp = 0;
        for (int i = pos; i < len && tp < ACARS_TEXT_MAX - 1; i++) {
            uint8_t c = raw[i] & 0x7F;
            if (c == 0x03 || c == 0x17)         /* ETX / ETB */
                break;
            if (c == '\r' || c == '\n' || c == '\t') {
                if (tp > 0 && m.text[tp - 1] != ' ')
                    m.text[tp++] = ' ';
            } else if (c >= 32 && c < 127) {
                m.text[tp++] = (char)c;
            }
        }
        while (tp > 0 && m.text[tp - 1] == ' ')
            m.text[--tp] = 0;
    }

    if (m.text[0] && extract_pos(m.text, &m.lat_e6, &m.lon_e6)) {
        m.has_pos = 1;
        acars_stats.rx_pos++;
    }
    store_msg_and_craft(&m);
}

void acars_ingest_vdl2_acars(uint32_t icao, const uint8_t *buf, int len)
{
    /* VDL2 ACARS payload starts right after 0xFF 0xFF 0x01 (SOH).
     * Strip trailing 2-byte BCS + DEL if present; ETX/ETB terminates body. */
    int body = len;
    for (int i = 12; i < len; i++) {
        uint8_t c = buf[i] & 0x7F;
        if (c == 0x03 || c == 0x17) {
            body = i;
            break;
        }
    }
    parse_arinc618(AV_SRC_VDL2, icao, buf, body);
}

void acars_ingest_vdl2_avlc(uint32_t src_icao, uint32_t dst_icao,
                            int is_gs, const char *label, const char *text,
                            int has_pos, int32_t lat_e6, int32_t lon_e6)
{
    struct acars_msg m;
    memset(&m, 0, sizeof m);
    m.src = is_gs ? AV_SRC_GSIF : AV_SRC_VDL2;
    m.icao = src_icao;
    format(m.label, sizeof m.label, "%s", label ? label : "VDL");
    if (text && text[0])
        format(m.text, sizeof m.text, "%s", text);
    else
        format(m.text, sizeof m.text, "-> %06lX", (unsigned long)(dst_icao & 0xFFFFFFu));
    m.has_pos = has_pos;
    m.lat_e6 = lat_e6;
    m.lon_e6 = lon_e6;
    m.tick_ms = now_ms();
    if (has_pos)
        acars_stats.rx_pos++;
    store_msg_and_craft(&m);
}

/* ------------------------------------------------------------ ARINC 618 byte FSM */

static void finish_frame(void)
{
    uint16_t want = (uint16_t)crc_rx[0] | ((uint16_t)crc_rx[1] << 8);
    uint16_t calc = acars_crc16(fbuf, flen);
    int fixed = 0;

    if (calc != want && parity_err_pos >= 0 && parity_err_pos < flen) {
        /* Try flipping each bit of the single parity-failing byte */
        for (int b = 0; b < 8; b++) {
            fbuf[parity_err_pos] ^= (uint8_t)(1u << b);
            if (acars_crc16(fbuf, flen) == want) {
                fixed = 1;
                calc = want;
                break;
            }
            fbuf[parity_err_pos] ^= (uint8_t)(1u << b);
        }
    }
    if (calc == want && flen >= 14) {
        acars_stats.rx_frames++;
        if (fixed)
            acars_stats.rx_fixed++;
        parse_arinc618(AV_SRC_ACARS, 0, fbuf, flen - 1); /* exclude ETX/ETB */
    } else {
        acars_stats.rx_crc_bad++;
    }
    fstate = ST_WSYN1;
    nbits = 1;
}

static void decode_byte(void)
{
    uint8_t ch = bit_inv ? (uint8_t)~outbits : outbits;

    switch (fstate) {
    case ST_WSYN1:
        /* Wait for SYN (0x16) in either Costas polarity (0x16 or ~0x16 = 0xE9) */
        if (outbits == 0x16) {
            bit_inv = 0;
            fstate = ST_WSYN2;
            nbits = 8;
        } else if (outbits == 0xE9) {
            bit_inv = 1;
            fstate = ST_WSYN2;
            nbits = 8;
        } else {
            nbits = 1;
        }
        return;
    case ST_WSYN2:
        if (ch == 0x16) {
            fstate = ST_WSOH;
            nbits = 8;
        } else {
            fstate = ST_WSYN1;
            nbits = 1;
        }
        return;
    case ST_WSOH:
        if (ch == 0x01) {               /* SOH (0x01: 1 one-bit -> odd parity MSB = 0) */
            fstate = ST_BODY;
            flen = 0;
            parity_err_pos = -1;
            nbits = 8;
        } else if (ch == 0x16) {
            nbits = 8;                  /* extra SYN */
        } else {
            fstate = ST_WSYN1;
            nbits = 1;
        }
        return;
    case ST_BODY:
        if (flen >= ACARS_FRAME_MAX) {
            fstate = ST_WSYN1;
            nbits = 1;
            return;
        }
        if (!odd_parity(ch))
            parity_err_pos = (parity_err_pos == -1) ? flen : -2;
        fbuf[flen++] = ch;
        /* ETX (0x03 -> odd parity 0x83) or ETB (0x17 -> odd parity 0x97) */
        if ((ch & 0x7F) == 0x03 || (ch & 0x7F) == 0x17) {
            fstate = ST_CRC1;
        }
        nbits = 8;
        return;
    case ST_CRC1:
        crc_rx[0] = ch;
        fstate = ST_CRC2;
        nbits = 8;
        return;
    case ST_CRC2:
        crc_rx[1] = ch;
        finish_frame();
        return;
    }
}

static void putbit(float v)
{
    outbits >>= 1;
    if (v > 0.0f)
        outbits |= 0x80;
    if (--nbits <= 0)
        decode_byte();
}

/* ------------------------------------------------------------ dv_mode hooks */

static void acars_rx_start(void)
{
    init_matched_filter();
    memset(in_i, 0, sizeof in_i);
    memset(in_q, 0, sizeof in_q);
    in_idx = 0;
    msk_phi = 0.0f;
    msk_clk = 0.0f;
    msk_df = 0.0f;
    msk_env = 0.0f;
    bp_x1 = bp_x2 = bp_y1 = bp_y2 = 0.0f;
    msk_s = 0;
    outbits = 0;
    nbits = 1;
    fstate = ST_WSYN1;
    bit_inv = 0;
    flen = 0;
    mon_dec = 0;
}

static void acars_rx_feed(const int16_t *samples, int n)
{
    int16_t mon_buf[96];
    int mon_n = 0;
    int mon_on = acars_audio_mon && radio.squelch_open && dv_pcm;

    for (int i = 0; i < n; i++) {
        float raw = (float)samples[i] * (1.0f / 16384.0f);
        /* RBJ biquad bandpass f0=1800 Hz Q=1.0 @ 24 kHz (flat over 1200..2400 Hz MSK) */
        float in = 0.1849999f * (raw - bp_x2) + 1.4523383f * bp_y1 - 0.6299982f * bp_y2;
        bp_x2 = bp_x1;
        bp_x1 = raw;
        bp_y2 = bp_y1;
        bp_y1 = in;

        float ae = in < 0.0f ? -in : in;
        msk_env += (ae > msk_env ? 0.02f : 0.001f) * (ae - msk_env);

        const float s_nom = TWO_PI_F * (1800.0f / (float)ACARS_FS);
        float s = s_nom + msk_df;

        if (mon_on) {
            if (++mon_dec >= 3) {
                mon_dec = 0;
                mon_buf[mon_n++] = (int16_t)(samples[i] / 2);
                if (mon_n >= 96) {
                    dv_pcm(mon_buf, mon_n);
                    mon_n = 0;
                }
            }
        }

        msk_phi += s;
        if (msk_phi >= TWO_PI_F)
            msk_phi -= TWO_PI_F;
        if (msk_phi < 0.0f)
            msk_phi += TWO_PI_F;

        in_i[in_idx] = in * vm_cos(msk_phi);
        in_q[in_idx] = -in * vm_sin(msk_phi);
        if (++in_idx >= FLEN)
            in_idx = 0;

        /* Decouple symbol clock from noise-induced carrier PLL drift */
        msk_clk += s_nom;
        if (msk_clk >= 1.5f * PI_F - 0.5f * s_nom) {
            msk_clk -= 1.5f * PI_F;

            int o = (int)((float)MFLTOVER * (msk_clk / s_nom + 0.5f));
            if (o < 0) o = 0;
            if (o > MFLTOVER) o = MFLTOVER;

            float vi = 0.0f, vq = 0.0f;
            int idx = in_idx;
            for (int j = 0; j < FLEN; j++, o += MFLTOVER) {
                float w = h_flt[o];
                vi += w * in_i[idx];
                vq += w * in_q[idx];
                if (++idx >= FLEN)
                    idx = 0;
            }
            float lvl = vm_sqrt(vi * vi + vq * vq) + 1e-8f;
            vi /= lvl;
            vq /= lvl;

            float vo, dphi;
            if (msk_s & 1) {
                vo = vq;
                dphi = (vo >= 0.0f) ? -vi : vi;
            } else {
                vo = vi;
                dphi = (vo >= 0.0f) ? vq : -vq;
            }
            putbit((msk_s & 2) ? -vo : vo);
            msk_s++;

            /* Decay PLL offset back to 0 during silence/noise so new bursts lock cleanly */
            if (msk_env < 0.04f && fstate == ST_WSYN1) {
                msk_df *= 0.90f;
            } else {
                msk_df = PLLC * msk_df + (1.0f - PLLC) * PLLG * dphi;
                if (msk_df > 0.015f) msk_df = 0.015f;
                if (msk_df < -0.015f) msk_df = -0.015f;
            }
        }
    }
    if (mon_n > 0 && dv_pcm)
        dv_pcm(mon_buf, mon_n);
}

const struct dv_mode dv_acars = {
    .name       = "ACARS",
    .rx_start   = acars_rx_start,
    .rx_samples = acars_rx_feed,
};

/* ------------------------------------------------------------ accessors */

int acars_msg_count(void)
{
    int n;
    taskENTER_CRITICAL();
    n = msg_n;
    taskEXIT_CRITICAL();
    return n;
}

int acars_msg_get(int newest_idx, struct acars_msg *out)
{
    int ok = 0;
    taskENTER_CRITICAL();
    if (newest_idx >= 0 && newest_idx < msg_n) {
        *out = msgs[newest_idx];
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

int acars_craft_count(void)
{
    int n;
    taskENTER_CRITICAL();
    n = craft_n;
    taskEXIT_CRITICAL();
    return n;
}

int acars_craft_get(int newest_idx, struct acars_craft *out)
{
    int ok = 0;
    taskENTER_CRITICAL();
    if (newest_idx >= 0 && newest_idx < craft_n) {
        *out = crafts[newest_idx];
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

uint32_t acars_seq(void)
{
    return seq_no;
}

void acars_clear(void)
{
    taskENTER_CRITICAL();
    msg_n = 0;
    craft_n = 0;
    seq_no++;
    taskEXIT_CRITICAL();
}

/* ------------------------------------------------------------ loopback self-test */

static uint8_t with_odd_parity(uint8_t c)
{
    c &= 0x7F;
    return odd_parity(c) ? c : (uint8_t)(c | 0x80);
}

int acars_self_test(void)
{
    /* Build a real ARINC 618 frame:
     * PREKEY (16 x 0xFF) + '+' + '*' + SYN + SYN + SOH + mode..ETX + CRC16 + DEL */
    uint8_t tx[160];
    int n = 0;

    for (int i = 0; i < 16; i++)
        tx[n++] = 0xFF;
    tx[n++] = with_odd_parity('+');
    tx[n++] = with_odd_parity('*');
    tx[n++] = with_odd_parity(0x16);    /* SYN */
    tx[n++] = with_odd_parity(0x16);    /* SYN */
    tx[n++] = with_odd_parity(0x01);    /* SOH */

    int body_start = n;
    const char *body = "2.F-G705\x15" "H1" "1" "\x02" "M01AAF0705POS N47.470 E000.550 FL350\x03";
    for (int i = 0; body[i]; i++)
        tx[n++] = with_odd_parity((uint8_t)body[i]);
    uint16_t crc = acars_crc16(tx + body_start, n - body_start);
    tx[n++] = (uint8_t)(crc & 0xFF);
    tx[n++] = (uint8_t)(crc >> 8);
    tx[n++] = 0x7F;
    tx[n++] = 0xFF;

    /* Modulate ARINC 618 MSK 2400 bps at 24 kHz (10 samples/bit):
     * 2400 Hz when bit == prev_bit (no transition), 1200 Hz on bit transition */
    uint32_t before_ok = acars_stats.rx_frames;
    acars_rx_start();

    float phase = 0.0f;
    int prev_bit = 1;
    int16_t pcm[80];
    int pn = 0;
    for (int i = 0; i < n; i++) {
        for (int b = 0; b < 8; b++) {
            int bit = (tx[i] >> b) & 1;
            float f = (bit == prev_bit) ? 2400.0f : 1200.0f;
            prev_bit = bit;
            float dp = TWO_PI_F * f / (float)ACARS_FS;
            for (int k = 0; k < 10; k++) {
                pcm[pn++] = (int16_t)(12000.0f * vm_cos(phase));
                phase += dp;
                if (phase >= TWO_PI_F)
                    phase -= TWO_PI_F;
                if (pn >= 80) {
                    acars_rx_feed(pcm, pn);
                    pn = 0;
                }
            }
        }
    }
    if (pn > 0)
        acars_rx_feed(pcm, pn);
    /* Flush matched filter delay */
    memset(pcm, 0, sizeof pcm);
    acars_rx_feed(pcm, 40);

    if (acars_stats.rx_frames != before_ok + 1)
        return -1;
    struct acars_msg m;
    if (!acars_msg_get(0, &m))
        return -2;
    if (!str_eq(m.reg, "F-G705") || !str_eq(m.flight, "AF0705") || !m.has_pos)
        return -3;
    return 0;
}
