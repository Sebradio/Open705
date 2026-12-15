/* RDS, the ARM's part: from the SHARC's complex baseband of the 57 kHz
 * subcarrier (src/dsp/rds.c: 6000 samples a second, I and Q words tagged
 * RDS_TAG_I, RDS_TAG_Q) to the station's data (IEC 62106 / EN 50067).
 *
 * The subcarrier carries 1187.5 bit/s: each bit differentially coded
 * (the bit sent is the data bit XOR the one sent before), then as a
 * biphase symbol, a pair of chips of opposite sign at 2375 chips/s, on
 * a suppressed carrier (DSB-SC: BPSK of the chips). So:
 *
 *   1. AGC: the samples to about unit magnitude.
 *   2. A Costas loop: the carrier's phase (and the little offset there
 *      is: the station's 57 kHz and our clock are both crystals). Its
 *      180 degree ambiguity does not matter: step 5 is differential.
 *   3. The chip clock (2375 Hz, 2.53 samples a chip): locked to the zero
 *      crossings of the real part, which fall on chip edges; each chip is
 *      taken half a chip later, interpolated. (Integrating from edge to
 *      edge instead was worse on the radio: 32 % of the bits' chip pairs
 *      with the same sign against 17 %; the 2.4 kHz low-pass spreads each
 *      edge over much of a chip.)
 *   4. Chips into bits: a bit's two chips have opposite signs; pairs
 *      across a bit edge have the same sign half the time. Of the two
 *      ways to pair, the one with fewer same-sign pairs is taken.
 *   5. Differential decoding: the data bit is this bit XOR the last.
 *   6. Blocks: 26 bits, 16 of data and a 10-bit check word, the CRC of
 *      the data (g(x) = x^10 + x^8 + x^7 + x^5 + x^4 + x^3 + 1) XOR an
 *      offset word that names the block: A, B, C, C' or D. Sync is two
 *      named blocks a whole number of blocks apart, in order; it is lost
 *      after 8 bad blocks in the last 16. While in sync a block whose check
 *      is wrong is corrected if the error is a burst of FIX_MAX bits or
 *      fewer (the code corrects up to 5, EN 50067 annex B): the syndrome
 *      left over names the burst (fix[], made once).
 *   7. Groups (A B C D): A is the PI code; B the group's type, TP, PTY;
 *      0A/0B: two characters of the PS name (and TA, M/S); 2A: four of
 *      the radio text, 2B: two; 4A: the clock time.
 *
 * scope_rx.c hands the words over in the dsp task, which has no VFP: there
 * rds_sample() only stores them in a ring (integers). The task "rds" (the
 * VFP's, portTASK_USES_FLOATING_POINT) takes them from there every 20 ms
 * and does all of the above (a few microseconds a sample), as refcal.c
 * does with its IQ. */
#include "FreeRTOS.h"
#include "task.h"
#include "dsp_math.h"
#include "rds.h"

#define FS_RDS 6000.0f
#define CHIPS 2375.0f
#define PI_F 3.14159265f

struct rds_state rds = { .pi = -1, .pty = -1, .rt_ab = -1 };
volatile int rds_want_clear = 1;     /* the first sample clears all */

/* ------------------------------------------------------------ the demodulator */

static int16_t pend_i;
static int have_i;
static float lvl = 1000.0f;             /* 1. the AGC's mean magnitude */
static float theta, freq;               /* 2. the Costas loop, radians, radians a sample */
static float ph, dph = CHIPS / FS_RDS;  /* 3. the chip clock: phase (edges at whole numbers), its step */
static float r_prev;
static float c_prev;                    /* 4. the last chip */
static uint32_t chip_n;                 /*    chips taken */
static float same[2];                   /*    same-sign rates of the pairs starting at even / odd chips */
static int b_prev;                      /* 5. the last bit sent */

/* ------------------------------------------------------------ the blocks */

#define OFF_A  0x0FC
#define OFF_B  0x198
#define OFF_C  0x168
#define OFF_CP 0x350
#define OFF_D  0x1B4

static uint32_t reg;                    /* the last 26 bits */
static uint32_t nbit;                   /* bits since start */
static int last_t = -1;                 /* not synced: the last named block, */
static uint32_t last_at;                /* and where it ended */
static int expect;                      /* synced: the next block, 0..3 = A..D */
static int in_block;                    /*         its bits so far */
static uint16_t hist;                   /*         the last 16 blocks, bit set: bad */
static uint16_t blk[4];                 /* this group's blocks */
static unsigned blk_ok;                 /*          which are good, bits 0..3 */
static int blk_cp;                      /*          C was C' */

/* The longest burst mended. The code corrects 5, but 416 of the 1024
 * syndromes then mean a burst: random rubbish would pass as mended 40 % of
 * the time. With 2, 51 of them: 5 %. */
#define FIX_MAX 2
static uint32_t fix[1024];              /* syndrome -> the burst it means, 0 none */
static int fix_ready;

static unsigned crc10(unsigned data)
{
    uint32_t r = (uint32_t)data << 10;

    for (int bit = 25; bit >= 10; bit--)
        if (r & 1u << bit)
            r ^= 0x5B9u << (bit - 10);
    return r & 0x3FF;
}

/* the offset word the 26 bits carry */
static unsigned syndrome(uint32_t w)
{
    return crc10(w >> 10 & 0xFFFF) ^ (w & 0x3FF);
}

/* every burst of 1..5 bits (first and last set) at every place in the 26
 * bits, by its syndrome; the first one found keeps a syndrome */
static void make_fix(void)
{
    for (int len = 1; len <= FIX_MAX; len++)
        for (unsigned mid = 0; mid < (len > 2 ? 1u << (len - 2) : 1u); mid++) {
            uint32_t pat = len == 1 ? 1 : (1u | mid << 1 | 1u << (len - 1));

            for (int at = 0; at + len <= 26; at++) {
                uint32_t e = pat << at;
                unsigned syn = syndrome(e);

                if (!fix[syn])
                    fix[syn] = e;
            }
        }
    fix_ready = 1;
}

static const unsigned offsets[4] = { OFF_A, OFF_B, OFF_C, OFF_D };

/* the block @w corrected to type @t (C: C or C'), 0 if it cannot be */
static int correct(uint32_t *w, int t, int *cp)
{
    unsigned s = syndrome(*w);

    if (!fix_ready)
        make_fix();
    for (int k = 0; k < (t == 2 ? 2 : 1); k++) {
        unsigned off = k ? OFF_CP : offsets[t];
        uint32_t e = fix[s ^ off];

        if (e) {
            *w ^= e;
            *cp = k;
            return 1;
        }
    }
    return 0;
}

/* 0..3 for A, B, C (or C': *cp set), D; -1 if none */
static int block_type(unsigned s, int *cp)
{
    *cp = 0;
    switch (s) {
    case OFF_A:  return 0;
    case OFF_B:  return 1;
    case OFF_C:  return 2;
    case OFF_CP: *cp = 1; return 2;
    case OFF_D:  return 3;
    default:     return -1;
    }
}

/* ------------------------------------------------------------ the groups */

static char rds_char(unsigned c)
{
    return c >= 0x20 && c < 0x7F ? (char)c : '?';
}

/* the date of modified Julian day @mjd (EN 50067 annex G) */
static void mjd_date(long mjd, int *y, int *m, int *d)
{
    int yp = (int)((mjd - 15078.2f) / 365.25f);
    int mp = (int)((mjd - 14956.1f - (int)(yp * 365.25f)) / 30.6001f);
    int k = mp == 14 || mp == 15;

    *d = (int)(mjd - 14956 - (int)(yp * 365.25f) - (int)(mp * 30.6001f));
    *y = yp + k + 1900;
    *m = mp - 1 - k * 12;
}

static void group(void)
{
    uint16_t b = blk[1], c = blk[2], d = blk[3];
    int type, ver;

    if (blk_ok & 1)
        rds.pi = blk[0];
    else if ((blk_ok & 4) && blk_cp)
        rds.pi = c;                     /* C' repeats the PI */
    if (!(blk_ok & 2))
        return;                         /* no B: the type is not known */
    type = b >> 12;
    ver = b >> 11 & 1;
    rds.groups++;
    rds.group_count[2 * type + ver]++;
    rds.tp = b >> 10 & 1;
    rds.pty = b >> 5 & 0x1F;
    if (type == 0) {                    /* 0A, 0B: the PS name */
        rds.ta = b >> 4 & 1;
        rds.ms = b >> 3 & 1;
        if (blk_ok & 8) {
            int seg = b & 3;

            rds.ps[2 * seg] = rds_char(d >> 8);
            rds.ps[2 * seg + 1] = rds_char(d & 0xFF);
            rds.ps_have |= 1u << seg;
        }
    } else if (type == 2) {             /* 2A, 2B: the radio text */
        int ab = b >> 4 & 1, addr = b & 0xF;
        unsigned ch[4];
        int n = 0, at;

        if (ab != rds.rt_ab) {          /* a new text: start again */
            for (int i = 0; i < 64; i++)
                rds.rt[i] = ' ';
            rds.rt[64] = 0;
            rds.rt_ab = ab;
        }
        if (!ver) {
            if ((blk_ok & 12) != 12)
                return;
            ch[0] = c >> 8, ch[1] = c & 0xFF, ch[2] = d >> 8, ch[3] = d & 0xFF;
            n = 4;
        } else {
            if (!(blk_ok & 8))
                return;
            ch[0] = d >> 8, ch[1] = d & 0xFF;
            n = 2;
        }
        at = addr * n;
        for (int i = 0; i < n && at + i < 64; i++) {
            if (ch[i] == 0x0D) {        /* the end of the text */
                rds.rt[at + i] = 0;
                break;
            }
            rds.rt[at + i] = rds_char(ch[i]);
        }
    } else if (type == 4 && !ver && (blk_ok & 12) == 12) {     /* 4A: the clock */
        long mjd = (long)(b & 3) << 15 | c >> 1;
        int utc = (((c & 1) << 4 | d >> 12) & 0x1F) * 60 + (d >> 6 & 0x3F);
        int off = (d & 0x1F) * 30 * (d & 0x20 ? -1 : 1);
        int t = utc + off;

        if (utc >= 24 * 60)
            return;
        while (t < 0)
            t += 24 * 60, mjd--;
        while (t >= 24 * 60)
            t -= 24 * 60, mjd++;
        mjd_date(mjd, &rds.ct_year, &rds.ct_mon, &rds.ct_day);
        rds.ct_hour = t / 60;
        rds.ct_min = t % 60;
        rds.ct_valid = 1;
    }
}

static void bit_in(int bit)
{
    int t, cp;

    rds.bits++;
    reg = (reg << 1 | (unsigned)bit) & 0x3FFFFFF;
    nbit++;
    if (!rds.synced) {
        if (nbit < 26)
            return;
        t = block_type(syndrome(reg), &cp);
        if (t < 0)
            return;
        if (last_t >= 0 && (nbit - last_at) % 26 == 0 && nbit - last_at <= 26 * 8 &&
            (last_t + (nbit - last_at) / 26) % 4 == (unsigned)t) {
            rds.synced = 1;
            rds.syncs++;
            hist = 0;
            in_block = 0;
            expect = (t + 1) % 4;
            blk_ok = 0;
            if (t == 3) {
                ;                       /* a group starts with the next block */
            } else {
                blk[t] = reg >> 10 & 0xFFFF;    /* this group's, from here */
                blk_ok = 1u << t;
                blk_cp = cp;
            }
        }
        last_t = t;
        last_at = nbit;
        return;
    }
    if (++in_block < 26)
        return;
    in_block = 0;
    t = block_type(syndrome(reg), &cp);
    hist <<= 1;
    if (t == expect) {
        blk[t] = reg >> 10 & 0xFFFF;
        blk_ok |= 1u << t;
        if (t == 2)
            blk_cp = cp;
        rds.blocks_ok++;
    } else {
        uint32_t w = reg;

        if (correct(&w, expect, &cp)) {         /* a short burst: mended */
            blk[expect] = w >> 10 & 0xFFFF;
            blk_ok |= 1u << expect;
            if (expect == 2)
                blk_cp = cp;
            rds.blocks_fixed++;
        } else {
            hist |= 1;
            rds.blocks_bad++;
        }
    }
    if (expect == 3) {                  /* the group is complete */
        group();
        blk_ok = 0;
        blk_cp = 0;
    }
    expect = (expect + 1) % 4;
    {
        int bad = 0;

        for (uint16_t h = hist; h; h &= h - 1)
            bad++;
        if (bad >= 8) {                 /* lost: search again */
            rds.synced = 0;
            last_t = -1;
        }
    }
}

/* ------------------------------------------------------------ chips and bits */

static void chip_in(float c)
{
    int par = (int)((chip_n - 1) & 1);  /* the parity of c_prev's chip */

    if (chip_n > 0) {
        int s = (c > 0.0f) == (c_prev > 0.0f);

        same[par] += 0.02f * ((float)s - same[par]);
        int al = same[0] <= same[1] ? 0 : 1;
        static int al_last;

        if (al != al_last) {
            al_last = al;
            rds.align_flips++;
        }
        rds.same0 = same[0];
        rds.same1 = same[1];
        if (par == al) {                /* c_prev starts a bit */
            int b = c_prev - c > 0.0f;

            bit_in(b ^ b_prev);
            b_prev = b;
        }
    }
    c_prev = c;
    chip_n++;
}

static void sample(float i, float q)
{
    float m, co, si, r, x, e;
    float p0, p1;

    rds.samples++;
    m = sqrt_(i * i + q * q);           /* 1. the AGC */
    lvl += 0.001f * (m - lvl);
    if (lvl < 1.0f)
        lvl = 1.0f;
    i /= lvl;
    q /= lvl;
    rds.level = lvl;

    co = cos_(theta);                   /* 2. the Costas loop */
    si = sin_(theta);
    r = i * co + q * si;
    x = q * co - i * si;
    e = r * x;
    if (e > 1.0f)
        e = 1.0f;
    else if (e < -1.0f)
        e = -1.0f;
    freq += 0.00002f * e;            /* narrow: the offset is a hertz or so */
    if (freq > 0.05f)
        freq = 0.05f;
    else if (freq < -0.05f)
        freq = -0.05f;
    theta += freq + 0.006f * e;
    while (theta > PI_F)
        theta -= 2.0f * PI_F;
    while (theta < -PI_F)
        theta += 2.0f * PI_F;
    rds.freq_hz = freq * FS_RDS / (2.0f * PI_F);
    rds.pi_pow += 0.001f * (r * r - rds.pi_pow);
    rds.pq_pow += 0.001f * (x * x - rds.pq_pow);
    rds.chip_hz = dph * FS_RDS;

    p0 = ph;                            /* 3. the chip clock over this sample */
    p1 = ph + dph;
    if ((r_prev > 0.0f) != (r > 0.0f) && r_prev != r) {        /* a zero crossing: a chip edge */
        float u = r_prev / (r_prev - r);
        float px = p0 + u * dph;
        float err = px - (float)(int)(px + 0.5f);              /* off the nearest edge */

        p1 -= 0.02f * err;
        dph -= 0.00005f * err * (CHIPS / FS_RDS);
    }
    if (p0 < 0.5f && p1 >= 0.5f) {      /* a chip's middle: take it */
        float u = (0.5f - p0) / (p1 - p0);

        chip_in(r_prev + u * (r - r_prev));
    }
    if (p1 >= 1.0f) {
        p1 -= 1.0f;
        if (p1 >= 0.5f)                 /* (the step back past a middle) */
            p1 = 0.49f;
    }
    if (p1 < 0.0f)
        p1 += 1.0f;
    ph = p1;
    r_prev = r;
}

/* ------------------------------------------------------------ the interface */

void rds_clear(void)
{
    rds_want_clear = 1;
}

static void do_clear(void)
{
    rds_want_clear = 0;
    rds.pi = -1;
    rds.pty = -1;
    rds.tp = rds.ta = rds.ms = 0;
    for (int i = 0; i < 8; i++)
        rds.ps[i] = ' ';
    rds.ps[8] = 0;
    rds.ps_have = 0;
    rds.rt[0] = 0;
    rds.rt_ab = -1;
    rds.ct_valid = 0;
    rds.synced = 0;
    last_t = -1;
    theta = freq = 0.0f;
    dph = CHIPS / FS_RDS;
}

#define RING 1024                       /* samples: 170 ms */
static int16_t ring_i[RING], ring_q[RING];
static volatile uint32_t n_in;          /* samples stored */
static uint32_t n_out;                  /* samples decoded */

/* the dsp task: integers only */
void rds_sample(int tag, int16_t s)
{
    if (tag == RDS_TAG_I) {
        pend_i = s;
        have_i = 1;
    } else if (have_i) {
        uint32_t n = n_in;

        ring_i[n % RING] = pend_i;
        ring_q[n % RING] = s;
        n_in = n + 1;
        have_i = 0;
    }
}

static void rds_task(void *arg)
{
    (void)arg;
    portTASK_USES_FLOATING_POINT();
    for (;;) {
        uint32_t n = n_in;

        vTaskDelay(pdMS_TO_TICKS(20));
        if (rds_want_clear)
            do_clear();
        if (n - n_out > RING)           /* fell behind: from what is left */
            n_out = n - RING;
        while (n_out != n) {
            sample((float)ring_i[n_out % RING], (float)ring_q[n_out % RING]);
            n_out++;
        }
    }
}

void rds_start(void)
{
    xTaskCreate(rds_task, "rds", 1024, 0, 1, 0);
}
