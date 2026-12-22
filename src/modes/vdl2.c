/* VDL Mode 2 (VDL2) D8PSK 31.5 kbps RX decoder (vdl2.h).
 *
 * Runs inside voc_task (with VFP enabled) on 24 kHz complex (I, Q) pairs from
 * src/dsp/armlink.c (RX_VDL2). Static buffers only (zero dynamic allocation). */
#include <stddef.h>
#include "FreeRTOS.h"
#include "task.h"
#include "dsp_math.h"
#include "vmath.h"
#include "lib.h"
#include "modes.h"
#include "acars.h"
#include "vdl2.h"

#define VDL2_FS          24000.0f
#define VDL2_SYM_RATE    10500.0f
#define VDL2_SPS         (VDL2_FS / VDL2_SYM_RATE)  /* 2.2857142857 samp/sym */
#define PI_F             3.14159265358979f
#define TWO_PI_F         (2.0f * PI_F)

#define PREAMBLE_SYMS    16
#define HEADER_BITS      25
#define TRLEN            17
#define HDRFECLEN        5
#define LFSR_IV          0x6959u

#define RS_N             255
#define RS_K             249
#define RS_NROOTS        6
#define RS_FCR           120
#define RS_POLY          0x187u

#define MAX_BURST_BLOCKS 4
#define MAX_BURST_BYTES  (MAX_BURST_BLOCKS * RS_N)  /* 1020 bytes max */
#define MAX_BURST_BITS   (MAX_BURST_BYTES * 8 + 64)
#define IQ_RING          128                        /* power of 2 */
#define SYNC_THRESHOLD   3.6f

struct vdl2_stats vdl2_stats;

/* ICAO Annex 10 VDL2 16-symbol preamble cumulative phases (rad) */
static const float pr_phase[PREAMBLE_SYMS] = {
     0.0f * PI_F / 4.0f,  3.0f * PI_F / 4.0f, -3.0f * PI_F / 4.0f,  1.0f * PI_F / 4.0f,
     1.0f * PI_F / 4.0f,  2.0f * PI_F / 4.0f,  0.0f * PI_F / 4.0f,  4.0f * PI_F / 4.0f,
    -3.0f * PI_F / 4.0f,  4.0f * PI_F / 4.0f, -2.0f * PI_F / 4.0f,  3.0f * PI_F / 4.0f,
     1.0f * PI_F / 4.0f, -2.0f * PI_F / 4.0f, -3.0f * PI_F / 4.0f,  0.0f * PI_F / 4.0f,
};

/* D8PSK Gray mapping (phase step idx 0..7 -> 3 bits MSB-first) */
static const uint8_t gray_dec[8] = { 0, 1, 3, 2, 6, 7, 5, 4 };
static const uint8_t gray_enc[8] = { 0, 1, 3, 2, 7, 6, 4, 5 };

/* 25-bit header parity-check matrix (ICAO Annex 10 Vol III §6.3.3) */
static const uint32_t hdr_H[HDRFECLEN] = {
    0x001FFE0u,                         /* 0000000011111111111110000 */
    0x07E0FF8u,                         /* 0011111100001111111101000 */
    0x18E30F4u,                         /* 1100011100110000111100100 */
    0x1B6A662u,                         /* 1101101101010011001100010 */
    0x0D3C951u,                         /* 0110100111100101010100001 */
};

static uint32_t hdr_synd[32];
static float    lr_x[PREAMBLE_SYMS];
static float    lr_denom;
static float    pr_dcos[PREAMBLE_SYMS], pr_dsin[PREAMBLE_SYMS]; /* conj(e^{j*(pr[i]-pr[i-1])}) */
static float    sinc_tab[64][6];        /* precomputed 6-tap Hann-windowed sinc table */
static uint8_t  gf_exp[512];
static uint8_t  gf_log[256];
static uint8_t  rs_gen[RS_NROOTS + 1];  /* generator poly for RS(255,249) encoder */
static int      tables_ready;

/* Demodulator ring & state */
static float    iq_i[IQ_RING], iq_q[IQ_RING];
static float    mf_i[5], mf_q[5];       /* 5-tap linear-phase matched filter ring */
static int      mf_pos;
static uint32_t iq_wr;
static float    sclk;                   /* next symbol time (relative to iq_wr) */
static float    prev_phi;
static float    freq_err;               /* rad / symbol */
static float    err_hist[3];
static int      state;                  /* 0=SYNC, 1=HDR, 2=DATA */
static uint16_t lfsr;
static uint32_t need_bits;
static uint32_t datalen_bits;
static uint32_t datalen_octets;
static uint32_t num_blocks;
static uint32_t last_blk_len;
static uint32_t fec_octets;

/* Static burst bit & RS buffers (zero heap) */
static uint8_t  bit_buf[MAX_BURST_BITS];
static uint32_t bit_len;
static uint32_t bit_desc_pos;
static uint8_t  raw_data[MAX_BURST_BYTES];
static uint8_t  raw_fec[MAX_BURST_BLOCKS * RS_NROOTS];
static uint8_t  rs_tab[MAX_BURST_BLOCKS][RS_N];
static uint8_t  hdlc_buf[1024];

static float wrap_pi(float a)
{
    while (a > PI_F)  a -= TWO_PI_F;
    while (a <= -PI_F) a += TWO_PI_F;
    return a;
}

static int parity32(uint32_t x)
{
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return (int)(x & 1u);
}

/* ------------------------------------------------------------ GF(256) & RS(255,249) */

static uint8_t gf_mul(uint8_t a, uint8_t b)
{
    if (!a || !b)
        return 0;
    return gf_exp[(int)gf_log[a] + (int)gf_log[b]];
}

static uint8_t gf_inv(uint8_t a)
{
    if (!a)
        return 0;
    return gf_exp[255 - gf_log[a]];
}

static void init_tables(void)
{
    if (tables_ready)
        return;

    /* Linear regression coefficients for PREAMBLE_SYMS = 16 */
    float mean = 0.5f * (float)(PREAMBLE_SYMS - 1);
    lr_denom = 0.0f;
    for (int i = 0; i < PREAMBLE_SYMS; i++) {
        lr_x[i] = (float)i - mean;
        lr_denom += lr_x[i] * lr_x[i];
    }

    /* Precomputed differential preamble conjugates for fast CFO-invariant sync */
    pr_dcos[0] = 1.0f;
    pr_dsin[0] = 0.0f;
    for (int i = 1; i < PREAMBLE_SYMS; i++) {
        float dp = pr_phase[i] - pr_phase[i - 1];
        pr_dcos[i] = vm_cos(dp);
        pr_dsin[i] = -vm_sin(dp);
    }

    /* Precomputed 64-phase x 6-tap Hann-windowed sinc interpolation table */
    for (int p = 0; p < 64; p++) {
        float frac = (float)p * (1.0f / 64.0f);
        float wsum = 0.0f;
        for (int j = 0; j < 6; j++) {
            float x = frac - (float)(j - 2);
            float w;
            if (x < 1e-5f && x > -1e-5f) {
                w = 1.0f;
            } else {
                float px = PI_F * x;
                float win = 0.5f * (1.0f + vm_cos(px * (1.0f / 3.0f)));
                w = (vm_sin(px) / px) * win;
            }
            sinc_tab[p][j] = w;
            wsum += w;
        }
        if (wsum > 1e-6f) {
            for (int j = 0; j < 6; j++)
                sinc_tab[p][j] /= wsum;
        }
    }

    /* Header 1-bit error syndrome lookup table (bits 0..24) */
    memset(hdr_synd, 0, sizeof hdr_synd);
    for (int bit = 0; bit < HEADER_BITS; bit++) {
        uint32_t mask = 1u << bit;
        uint32_t s = 0;
        for (int r = 0; r < HDRFECLEN; r++)
            s |= (uint32_t)parity32(mask & hdr_H[r]) << (HDRFECLEN - 1 - r);
        if (s < 32 && hdr_synd[s] == 0)
            hdr_synd[s] = mask;
    }

    /* GF(256) with primitive polynomial 0x187 */
    uint32_t v = 1;
    gf_log[0] = 0;
    for (int i = 0; i < 255; i++) {
        gf_exp[i] = (uint8_t)v;
        gf_exp[i + 255] = (uint8_t)v;
        gf_log[v] = (uint8_t)i;
        v <<= 1;
        if (v & 0x100u)
            v ^= RS_POLY;
    }
    gf_exp[510] = gf_exp[0];
    gf_exp[511] = gf_exp[1];

    /* RS generator polynomial g(x) = prod_{i=0..5} (x - alpha^(FCR+i)) */
    memset(rs_gen, 0, sizeof rs_gen);
    rs_gen[0] = 1;
    for (int i = 0; i < RS_NROOTS; i++) {
        uint8_t root = gf_exp[(RS_FCR + i) % 255];
        for (int j = i + 1; j > 0; j--)
            rs_gen[j] = (uint8_t)(rs_gen[j] ^ gf_mul(rs_gen[j - 1], root));
    }
    tables_ready = 1;
}

static int get_fec_octetcount(uint32_t len)
{
    if (len >= 68) return 6;
    if (len >= 31) return 4;
    if (len >= 3)  return 2;
    return 0;
}

/* Systematic RS(255,249) encoder (used by self-test): computes 6 parity bytes
 * at blk[249..254] from blk[0..248]. */
static void rs_encode_block(uint8_t blk[RS_N])
{
    uint8_t rem[RS_NROOTS];
    memset(rem, 0, sizeof rem);
    for (int i = 0; i < RS_K; i++) {
        uint8_t fb = (uint8_t)(blk[i] ^ rem[0]);
        for (int j = 0; j < RS_NROOTS - 1; j++)
            rem[j] = (uint8_t)(rem[j + 1] ^ gf_mul(rs_gen[j + 1], fb));
        rem[RS_NROOTS - 1] = gf_mul(rs_gen[RS_NROOTS], fb);
    }
    for (int j = 0; j < RS_NROOTS; j++)
        blk[RS_K + j] = rem[j];
}

/* RS(255,249) decoder with optional known erasures at missing tail parity bytes.
 * Returns number of corrected data/parity bytes (>=0) or -1 if uncorrectable. */
static int rs_decode_block(uint8_t blk[RS_N], int num_fec, int data_len)
{
    uint8_t s[RS_NROOTS];
    int n_eras = RS_NROOTS - num_fec;
    int eras_pos[RS_NROOTS];
    int syn_nz = 0;

    if (num_fec <= 0)
        return 0;

    /* Missing parity bytes at blk[249 + num_fec .. 254] are zeroed erasures */
    for (int e = 0; e < n_eras; e++) {
        int idx = RS_K + num_fec + e;
        blk[idx] = 0;
        eras_pos[e] = idx;
    }

    /* Evaluate syndromes S[j] = sum_{i=0..254} blk[i] * alpha^((FCR+j)*(254-i)) */
    for (int j = 0; j < RS_NROOTS; j++) {
        uint8_t a = gf_exp[(RS_FCR + j) % 255];
        uint8_t val = 0;
        for (int i = 0; i < RS_N; i++)
            val = (uint8_t)(gf_mul(val, a) ^ blk[i]);
        s[j] = val;
        if (val)
            syn_nz = 1;
    }
    if (!syn_nz)
        return 0;

    /* Initialize error+erasure locator Lambda(x) from known erasures */
    uint8_t lam[RS_NROOTS + 2], b_poly[RS_NROOTS + 2], tmp[RS_NROOTS + 2];
    memset(lam, 0, sizeof lam);
    lam[0] = 1;
    for (int e = 0; e < n_eras; e++) {
        uint8_t x = gf_exp[(254 - eras_pos[e]) % 255];
        for (int j = e + 1; j > 0; j--)
            lam[j] = (uint8_t)(lam[j] ^ gf_mul(lam[j - 1], x));
    }
    memcpy(b_poly, lam, sizeof lam);
    int deg_l = n_eras;
    int shift = 1;

    /* Berlekamp-Massey for remaining errors */
    for (int r = n_eras; r < RS_NROOTS; r++) {
        uint8_t disc = 0;
        for (int j = 0; j <= deg_l; j++)
            disc ^= gf_mul(lam[j], s[r - j]);
        if (disc == 0) {
            shift++;
        } else {
            memcpy(tmp, lam, sizeof lam);
            for (int j = 0; j + shift <= RS_NROOTS; j++)
                lam[j + shift] ^= gf_mul(disc, b_poly[j]);
            if (2 * (deg_l - n_eras) <= r - n_eras) {
                uint8_t inv_d = gf_inv(disc);
                for (int j = 0; j <= RS_NROOTS; j++)
                    b_poly[j] = gf_mul(tmp[j], inv_d);
                deg_l = r + 1 - deg_l + n_eras;
                shift = 1;
            } else {
                shift++;
            }
        }
    }
    /* Compute true degree of lam */
    int deg = RS_NROOTS;
    while (deg > 0 && lam[deg] == 0)
        deg--;
    if (2 * (deg - n_eras) + n_eras > RS_NROOTS)
        return -1;

    /* Chien search: find roots alpha^(-p) -> error location index = 254 - p */
    int err_idx[RS_NROOTS + 1];
    uint8_t err_x[RS_NROOTS + 1];
    int n_roots = 0;
    for (int i = 0; i < RS_N; i++) {
        int p = 254 - i;
        uint8_t x_inv = gf_exp[(255 - (p % 255)) % 255];
        uint8_t eval = lam[0], xp = 1;
        for (int j = 1; j <= deg; j++) {
            xp = gf_mul(xp, x_inv);
            eval ^= gf_mul(lam[j], xp);
        }
        if (eval == 0) {
            if (n_roots >= RS_NROOTS)
                return -1;
            err_idx[n_roots] = i;
            err_x[n_roots] = gf_exp[p % 255];
            n_roots++;
        }
    }
    if (n_roots != deg)
        return -1;
    /* Shortened RS block: reject any root landing in the virtual zero-padding */
    for (int k = 0; k < n_roots; k++) {
        if (err_idx[k] >= data_len && err_idx[k] < RS_K)
            return -1;
    }

    /* Omega(x) = S(x) * Lambda(x) mod x^NROOTS */
    uint8_t omg[RS_NROOTS];
    memset(omg, 0, sizeof omg);
    for (int i = 0; i < RS_NROOTS; i++) {
        uint8_t sum = 0;
        for (int j = 0; j <= i && j <= deg; j++)
            sum ^= gf_mul(lam[j], s[i - j]);
        omg[i] = sum;
    }

    /* Forney formula: e_k = -X_k^(1-FCR) * Omega(X_k^-1) / Lambda'(X_k^-1) */
    for (int k = 0; k < n_roots; k++) {
        uint8_t xk = err_x[k];
        uint8_t xk_inv = gf_inv(xk);
        uint8_t num = 0, xp = 1;
        for (int j = 0; j < RS_NROOTS; j++) {
            num ^= gf_mul(omg[j], xp);
            xp = gf_mul(xp, xk_inv);
        }
        /* Formal derivative in char 2: sum of odd terms lam[1] + lam[3]*x^-2 + ... */
        uint8_t den = 0;
        xp = 1;
        for (int j = 1; j <= deg; j += 2) {
            den ^= gf_mul(lam[j], xp);
            xp = gf_mul(xp, gf_mul(xk_inv, xk_inv));
        }
        if (den == 0)
            return -1;
        /* X_k^(1 - FCR) = alpha^(p * (256 - FCR) mod 255) */
        int p = 254 - err_idx[k];
        int exp_pow = (p * (255 + 1 - RS_FCR)) % 255;
        uint8_t mag = gf_mul(gf_exp[exp_pow], gf_mul(num, gf_inv(den)));
        blk[err_idx[k]] ^= mag;
    }

    /* Final syndrome re-verification */
    for (int j = 0; j < RS_NROOTS; j++) {
        uint8_t a = gf_exp[(RS_FCR + j) % 255];
        uint8_t val = 0;
        for (int i = 0; i < RS_N; i++)
            val = (uint8_t)(gf_mul(val, a) ^ blk[i]);
        if (val != 0)
            return -1;
    }
    return n_roots - n_eras;
}

/* ------------------------------------------------------------ AVLC & HDLC */

static uint16_t hdlc_crc16(const uint8_t *buf, int len)
{
    uint16_t crc = 0xFFFFu;
    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
    }
    return crc;
}

static uint32_t rev_bits(uint32_t v, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++) {
        r = (r << 1) | (v & 1u);
        v >>= 1;
    }
    return r;
}

/* Decode 4-byte ICAO AVLC address -> 24-bit ICAO + 3-bit type */
static void decode_avlc_addr(const uint8_t a[4], uint32_t *icao, int *atype)
{
    /* Each byte carries 7 address bits in bits 7..1; bit 0 is extension/status.
     * ICAO 27-bit value = [24-bit addr (LSB-first across bytes)][3-bit type]. */
    uint32_t raw28 = ((uint32_t)(a[0] >> 1))
                   | ((uint32_t)(a[1] >> 1) << 7)
                   | ((uint32_t)(a[2] >> 1) << 14)
                   | ((uint32_t)(a[3] >> 1) << 21);
    *icao  = rev_bits(raw28 & 0xFFFFFFu, 24);
    *atype = (int)rev_bits((raw28 >> 24) & 0x7u, 3);
}

/* Try to parse GSIF XID parameter 0x84 (Ground Station Location in 0.1 deg) */
static int parse_xid_gs_pos(const uint8_t *p, int len, int32_t *lat_e6, int32_t *lon_e6)
{
    /* XID info: format(1)=0x82, group(1)=0x80/0xF0, glen(2 BE), then TLVs */
    int i = 0;
    while (i + 4 <= len) {
        uint8_t grp = p[i];
        if (grp == 0x82 && i + 4 <= len) {
            i++;
            continue;
        }
        if ((grp == 0x80 || grp == 0xF0) && i + 3 <= len) {
            int glen = ((int)p[i + 1] << 8) | p[i + 2];
            int end = i + 3 + glen;
            if (end > len) end = len;
            int k = i + 3;
            while (k + 2 <= end) {
                uint8_t id = p[k], plen = p[k + 1];
                if (k + 2 + plen > end)
                    break;
                if (grp == 0xF0 && id == 0x84 && plen == 3) {
                    /* 12-bit signed lat (0.1 deg) + 12-bit signed lon (0.1 deg) */
                    int la = ((int)p[k + 2] << 4) | (p[k + 3] >> 4);
                    int lo = (((int)p[k + 3] & 0x0F) << 8) | p[k + 4];
                    if (la & 0x800) la -= 0x1000;
                    if (lo & 0x800) lo -= 0x1000;
                    if (la >= -900 && la <= 900 && lo >= -1800 && lo <= 1800) {
                        *lat_e6 = (int32_t)la * 100000;
                        *lon_e6 = (int32_t)lo * 100000;
                        return 1;
                    }
                }
                k += 2 + plen;
            }
            i = end;
        } else {
            i++;
        }
    }
    return 0;
}

static void parse_avlc(const uint8_t *buf, int len)
{
    if (len < 11)
        return;
    if (hdlc_crc16(buf, len) != 0xF0B8u) {
        vdl2_stats.avlc_bad++;
        return;
    }
    vdl2_stats.avlc_ok++;
    len -= 2;                           /* strip FCS */

    uint32_t dst_icao, src_icao;
    int dst_type, src_type;
    decode_avlc_addr(buf + 0, &dst_icao, &dst_type);
    decode_avlc_addr(buf + 4, &src_icao, &src_type);

    uint8_t ctrl = buf[8];
    const uint8_t *info = buf + 9;
    int info_len = len - 9;
    int is_gs = (src_type == 4 || src_type == 5);

    if ((ctrl & 0x01u) == 0) {
        /* AVLC Information (I) frame */
        if (info_len > 15 && info[0] == 0xFF && info[1] == 0xFF && info[2] == 0x01) {
            vdl2_stats.acars_ok++;
            acars_ingest_vdl2_acars(src_icao, info + 3, info_len - 3);
            return;
        }
        char desc[48];
        format(desc, sizeof desc, "I-frame (%d o) -> %06lX", info_len,
               (unsigned long)(dst_icao & 0xFFFFFFu));
        acars_ingest_vdl2_avlc(src_icao, dst_icao, is_gs, "I", desc, 0, 0, 0);
    } else if ((ctrl & 0xEFu) == 0xAFu) {
        /* XID / GSIF frame (Ground Station Info or Handshake) */
        int32_t la = 0, lo = 0;
        int has_pos = parse_xid_gs_pos(info, info_len, &la, &lo);
        const char *lbl = (dst_type == 7) ? "GSF" : "XID";
        char desc[48];
        if (dst_type == 7)
            format(desc, sizeof desc, "Station sol VDL2 (%06lX)", (unsigned long)src_icao);
        else
            format(desc, sizeof desc, "XID -> %06lX", (unsigned long)dst_icao);
        acars_ingest_vdl2_avlc(src_icao, dst_icao, is_gs || dst_type == 7, lbl, desc, has_pos, la, lo);
    } else if ((ctrl & 0x03u) == 0x01u) {
        /* Supervisory (RR / RNR / REJ / SREJ) */
        static const char *const snames[4] = { "RR", "RNR", "REJ", "SRJ" };
        acars_ingest_vdl2_avlc(src_icao, dst_icao, is_gs,
                               snames[(ctrl >> 2) & 3], 0, 0, 0, 0);
    }
}

/* ------------------------------------------------------------ VDL2 burst decoder */

static void descramble_new_bits(void)
{
    for (uint32_t i = bit_desc_pos; i < bit_len; i++) {
        uint8_t b = (uint8_t)(((lfsr >> 0) ^ (lfsr >> 14)) & 1u);
        lfsr = (uint16_t)((lfsr >> 1) | ((uint16_t)b << 14));
        bit_buf[i] ^= b;
    }
    bit_desc_pos = bit_len;
}

static void decode_burst_data(void)
{
    descramble_new_bits();

    uint32_t pos = HEADER_BITS;
    for (uint32_t i = 0; i < datalen_octets; i++) {
        uint8_t b = 0;
        for (int k = 0; k < 8; k++)
            b |= (uint8_t)(bit_buf[pos++] << k);
        raw_data[i] = b;
    }
    for (uint32_t i = 0; i < fec_octets; i++) {
        uint8_t b = 0;
        for (int k = 0; k < 8; k++)
            b |= (uint8_t)(bit_buf[pos++] << k);
        raw_fec[i] = b;
    }

    /* Deinterleave data (column-major across num_blocks) */
    memset(rs_tab, 0, sizeof rs_tab);
    uint32_t di = 0;
    for (uint32_t c = 0; c < RS_K && di < datalen_octets; c++) {
        for (uint32_t r = 0; r < num_blocks && di < datalen_octets; r++) {
            if (r == num_blocks - 1 && c >= last_blk_len)
                continue;
            rs_tab[r][c] = raw_data[di++];
        }
    }
    /* Deinterleave FEC parity bytes */
    uint32_t last_fec = (uint32_t)get_fec_octetcount(last_blk_len);
    uint32_t fi = 0;
    for (uint32_t c = 0; c < RS_NROOTS && fi < fec_octets; c++) {
        for (uint32_t r = 0; r < num_blocks && fi < fec_octets; r++) {
            uint32_t rf = (r == num_blocks - 1) ? last_fec : RS_NROOTS;
            if (c >= rf)
                continue;
            rs_tab[r][RS_K + c] = raw_fec[fi++];
        }
    }

    /* RS(255,249) verify & correct each block, reconstruct bit stream */
    uint32_t out_bits = 0;
    for (uint32_t r = 0; r < num_blocks; r++) {
        int nf = (r == num_blocks - 1) ? (int)last_fec : RS_NROOTS;
        int dl = (r == num_blocks - 1) ? (int)last_blk_len : RS_K;
        int rc = rs_decode_block(rs_tab[r], nf, dl);
        if (rc < 0) {
            vdl2_stats.rs_bad++;
            return;
        }
        vdl2_stats.rs_ok++;
        if (rc > 0)
            vdl2_stats.rs_fixed += (uint32_t)rc;
        uint32_t blen = (r == num_blocks - 1) ? last_blk_len : RS_K;
        for (uint32_t c = 0; c < blen && out_bits < datalen_bits; c++) {
            for (int k = 0; k < 8 && out_bits < datalen_bits; k++)
                bit_buf[out_bits++] = (uint8_t)((rs_tab[r][c] >> k) & 1u);
        }
    }

    /* HDLC flag-delimited bit unstuffing -> AVLC frames */
    int ones = 0, in_frame = 0;
    int h_bytes = 0, h_bits = 0;
    uint8_t cur_byte = 0;

    for (uint32_t i = 0; i < out_bits; i++) {
        uint8_t bit = bit_buf[i];
        if (bit) {
            ones++;
            if (ones > 6) {
                in_frame = 0;
                h_bytes = h_bits = 0;
                continue;
            }
            if (in_frame) {
                cur_byte |= (uint8_t)(1u << h_bits);
                if (++h_bits == 8) {
                    if (h_bytes < (int)sizeof hdlc_buf)
                        hdlc_buf[h_bytes++] = cur_byte;
                    cur_byte = 0;
                    h_bits = 0;
                }
            }
        } else {
            if (ones == 6) {
                /* 0x7E flag: its leading 0 + 6 ones sit in cur_byte (h_bits == 7) */
                if (in_frame && h_bytes >= 11 && h_bits == 7) {
                    parse_avlc(hdlc_buf, h_bytes);
                }
                in_frame = 1;
                h_bytes = h_bits = 0;
                cur_byte = 0;
            } else if (ones == 5) {
                /* Stuffed 0 bit: discard */
            } else if (in_frame) {
                if (++h_bits == 8) {
                    if (h_bytes < (int)sizeof hdlc_buf)
                        hdlc_buf[h_bytes++] = cur_byte;
                    cur_byte = 0;
                    h_bits = 0;
                }
            }
            ones = 0;
        }
    }
}

static void handle_bits_ready(void)
{
    if (state == 1) {
        descramble_new_bits();
        uint32_t hdr = 0;
        for (int i = 0; i < HEADER_BITS; i++)
            hdr = (hdr << 1) | bit_buf[i];
        hdr &= (1u << (TRLEN + HDRFECLEN)) - 1u;

        /* Compute 5-bit syndrome and apply 1-bit correction */
        uint32_t syn = 0;
        for (int r = 0; r < HDRFECLEN; r++)
            syn |= (uint32_t)parity32(hdr & hdr_H[r]) << (HDRFECLEN - 1 - r);
        hdr ^= hdr_synd[syn];
        if ((hdr & ((1u << (TRLEN + HDRFECLEN)) - 1u)) != hdr) {
            vdl2_stats.hdr_bad++;
            state = 0;
            return;
        }
        datalen_bits = rev_bits((hdr >> HDRFECLEN) & ((1u << TRLEN) - 1u), TRLEN);
        datalen_octets = (datalen_bits + 7u) / 8u;
        if (datalen_bits < 96 || datalen_octets > MAX_BURST_BLOCKS * RS_K) {
            vdl2_stats.hdr_bad++;
            state = 0;
            return;
        }
        num_blocks = datalen_octets / RS_K;
        last_blk_len = datalen_octets % RS_K;
        fec_octets = num_blocks * RS_NROOTS;
        if (last_blk_len != 0) {
            num_blocks++;
            fec_octets += (uint32_t)get_fec_octetcount(last_blk_len);
        } else {
            last_blk_len = RS_K;
        }
        if (fec_octets == 0 || num_blocks > MAX_BURST_BLOCKS) {
            vdl2_stats.hdr_bad++;
            state = 0;
            return;
        }
        vdl2_stats.hdr_ok++;
        need_bits = HEADER_BITS + 8u * (datalen_octets + fec_octets);
        if (need_bits > MAX_BURST_BITS - 8) {
            state = 0;
            return;
        }
        state = 2;
    } else if (state == 2) {
        decode_burst_data();
        state = 0;
    }
}

/* ------------------------------------------------------------ D8PSK demodulator */

/* 6-tap Hann-windowed sinc interpolation using precomputed table (zero trig at runtime). */
static void iq_interp(float lag, float *oi, float *oq)
{
    int base = (int)lag;
    float frac = lag - (float)base;
    int ph = (int)(frac * 64.0f + 0.5f);
    if (ph >= 64) {
        ph = 0;
        base++;
    } else if (ph < 0) {
        ph = 0;
    }
    const float *h = sinc_tab[ph];
    float ri = 0.0f, rq = 0.0f;

    /* Taps k = -2..+3 relative to base */
    uint32_t idx = (iq_wr - 1u - (uint32_t)(base - 2)) & (IQ_RING - 1u);
    for (int j = 0; j < 6; j++) {
        float w = h[j];
        ri += w * iq_i[idx];
        rq += w * iq_q[idx];
        idx = (idx - 1u) & (IQ_RING - 1u);
    }
    *oi = ri;
    *oq = rq;
}

/* Ultra-fast CFO-invariant differential preamble correlation (0..1, zero atan2/sin/cos). */
static float preamble_fast_corr(float end_lag)
{
    float prev_i = 0.0f, prev_q = 0.0f;
    float acc_r = 0.0f, acc_i = 0.0f;
    float e_sum = 0.0f;

    for (int i = 0; i < PREAMBLE_SYMS; i++) {
        float lag = end_lag + (float)(PREAMBLE_SYMS - 1 - i) * VDL2_SPS;
        float re, im;
        iq_interp(lag, &re, &im);
        e_sum += re * re + im * im;
        if (i > 0) {
            float dr = re * prev_i + im * prev_q;
            float di = im * prev_i - re * prev_q;
            acc_r += dr * pr_dcos[i] - di * pr_dsin[i];
            acc_i += dr * pr_dsin[i] + di * pr_dcos[i];
        }
        prev_i = re;
        prev_q = im;
    }
    if (e_sum < 0.02f)
        return 0.0f;
    float nrm = e_sum * ((float)(PREAMBLE_SYMS - 1) / (float)PREAMBLE_SYMS);
    return (acc_r * acc_r + acc_i * acc_i) / (nrm * nrm + 1e-8f);
}

/* Evaluate 16-symbol preamble phase error with linear-regression freq offset */
static float preamble_error(float end_lag, float *out_ferr, float *out_last_phi)
{
    float errvec[PREAMBLE_SYMS];
    float mean = 0.0f, prev_e = 0.0f, unwrap = 0.0f, last_phi = 0.0f;
    float pwr_sum = 0.0f;

    for (int i = 0; i < PREAMBLE_SYMS; i++) {
        float lag = end_lag + (float)(PREAMBLE_SYMS - 1 - i) * VDL2_SPS;
        float re, im;
        iq_interp(lag, &re, &im);
        pwr_sum += re * re + im * im;
        float phi = atan2_(im, re);
        last_phi = phi;
        float ce = wrap_pi(phi - pr_phase[i]);
        if (i > 0) {
            float diff = ce - prev_e;
            if (diff > PI_F)       unwrap -= TWO_PI_F;
            else if (diff < -PI_F) unwrap += TWO_PI_F;
        }
        prev_e = ce;
        errvec[i] = ce + unwrap;
        mean += errvec[i];
    }
    if (pwr_sum < 0.01f)                /* silence / noise floor guard */
        return 1000.0f;

    mean /= (float)PREAMBLE_SYMS;
    float ferr = 0.0f;
    for (int i = 0; i < PREAMBLE_SYMS; i++) {
        errvec[i] -= mean;
        ferr += lr_x[i] * errvec[i];
    }
    ferr /= lr_denom;
    if (ferr > 1.5f || ferr < -1.5f)    /* > ~2.5 kHz offset: reject false match */
        return 1000.0f;

    float err = 0.0f;
    for (int i = 0; i < PREAMBLE_SYMS; i++) {
        float d = errvec[i] - ferr * lr_x[i];
        err += d * d;
    }
    *out_ferr = ferr;
    *out_last_phi = last_phi;
    return err;
}

static void vdl2_rx_start(void)
{
    init_tables();
    memset(iq_i, 0, sizeof iq_i);
    memset(iq_q, 0, sizeof iq_q);
    memset(mf_i, 0, sizeof mf_i);
    memset(mf_q, 0, sizeof mf_q);
    mf_pos = 0;
    iq_wr = 0;
    sclk = 0.0f;
    prev_phi = 0.0f;
    freq_err = 0.0f;
    err_hist[0] = err_hist[1] = err_hist[2] = 1000.0f;
    state = 0;
    bit_len = 0;
    bit_desc_pos = 0;
}

/* Expects interleaved 24 kHz complex (I, Q) pairs: samples[2*k]=I, samples[2*k+1]=Q */
static void vdl2_rx_feed(const int16_t *samples, int n)
{
    static const float mf_h[5] = { -0.04f, 0.24f, 0.60f, 0.24f, -0.04f };
    int pairs = n / 2;

    for (int k = 0; k < pairs; k++) {
        float ri = (float)samples[2 * k]     * (1.0f / 8192.0f);
        float rq = (float)samples[2 * k + 1] * (1.0f / 8192.0f);
        mf_i[mf_pos] = ri;
        mf_q[mf_pos] = rq;
        float fi = 0.0f, fq = 0.0f;
        for (int j = 0; j < 5; j++) {
            int idx = (mf_pos - j + 5) % 5;
            fi += mf_h[j] * mf_i[idx];
            fq += mf_h[j] * mf_q[idx];
        }
        mf_pos = (mf_pos + 1) % 5;
        iq_i[iq_wr & (IQ_RING - 1u)] = fi;
        iq_q[iq_wr & (IQ_RING - 1u)] = fq;
        iq_wr++;

        if (state == 0) {
            if (iq_wr < 44u)
                continue;
            /* Fast CFO-invariant differential gate: skips expensive atan2/unwrap on noise */
            float fc = preamble_fast_corr(3.0f);
            float e = 1000.0f;
            if (fc > 0.30f) {
                float ferr = 0.0f, lphi = 0.0f;
                e = preamble_error(3.0f, &ferr, &lphi);
            }
            err_hist[2] = err_hist[1];
            err_hist[1] = err_hist[0];
            err_hist[0] = e;
            if (err_hist[1] < SYNC_THRESHOLD && err_hist[0] > err_hist[1] && err_hist[2] >= err_hist[1]) {
                /* Parabolic sub-sample vertex refinement around lag = 4.0 */
                float denom = 2.0f * (err_hist[2] - 2.0f * err_hist[1] + err_hist[0]);
                float delta = (denom > 1e-6f) ? (err_hist[2] - err_hist[0]) / denom : 0.0f;
                if (delta > 0.5f) delta = 0.5f;
                if (delta < -0.5f) delta = -0.5f;
                float best_lag = 4.0f - delta;
                float best_ferr = 0.0f, best_phi = 0.0f;
                if (preamble_error(best_lag, &best_ferr, &best_phi) < SYNC_THRESHOLD) {
                    vdl2_stats.preambles++;
                    prev_phi = best_phi;
                    freq_err = best_ferr;
                    sclk = VDL2_SPS - (best_lag - 3.0f);
                    state = 1;
                    lfsr = LFSR_IV;
                    bit_len = 0;
                    bit_desc_pos = 0;
                    need_bits = HEADER_BITS;
                    err_hist[0] = err_hist[1] = err_hist[2] = 1000.0f;
                }
            }
        } else {
            sclk -= 1.0f;
            while (sclk <= 0.0f && state != 0) {
                float lag = 3.0f - sclk;
                float re, im;
                iq_interp(lag, &re, &im);
                float phi = atan2_(im, re);
                float dphi = wrap_pi(phi - prev_phi - freq_err);
                prev_phi = phi;

                /* Quantize to nearest multiple of pi/4 */
                float q = dphi * (4.0f / PI_F);
                int qi = (q >= 0.0f) ? (int)(q + 0.5f) : (int)(q - 0.5f);
                float perr = wrap_pi(dphi - (float)qi * (PI_F / 4.0f));
                freq_err += 0.015f * perr;

                int idx = qi & 7;
                uint8_t sym = gray_dec[idx];
                if (bit_len + 3 <= MAX_BURST_BITS) {
                    bit_buf[bit_len++] = (uint8_t)((sym >> 2) & 1u);
                    bit_buf[bit_len++] = (uint8_t)((sym >> 1) & 1u);
                    bit_buf[bit_len++] = (uint8_t)(sym & 1u);
                }
                sclk += VDL2_SPS;
                if (bit_len >= need_bits)
                    handle_bits_ready();
            }
        }
    }
}

const struct dv_mode dv_vdl2 = {
    .name       = "VDL2",
    .rx_start   = vdl2_rx_start,
    .rx_samples = vdl2_rx_feed,
};

/* ------------------------------------------------------------ loopback self-test */

static void encode_avlc_addr(uint8_t out[4], uint32_t icao, int atype, int ext)
{
    uint32_t raw28 = rev_bits(icao & 0xFFFFFFu, 24)
                   | (rev_bits((uint32_t)(atype & 7), 3) << 24);
    out[0] = (uint8_t)(((raw28 >> 0)  & 0x7Fu) << 1);
    out[1] = (uint8_t)(((raw28 >> 7)  & 0x7Fu) << 1);
    out[2] = (uint8_t)(((raw28 >> 14) & 0x7Fu) << 1);
    out[3] = (uint8_t)((((raw28 >> 21) & 0x7Fu) << 1) | (ext ? 1u : 0u));
}

int vdl2_self_test(void)
{
    init_tables();

    /* 1. Build a genuine AVLC I-frame carrying an ACARS-over-VDL2 payload */
    uint8_t avlc[128];
    int alen = 0;
    encode_avlc_addr(avlc + alen, 0x208001u, 4, 0); alen += 4;  /* dst: GS */
    encode_avlc_addr(avlc + alen, 0x394A01u, 1, 1); alen += 4;  /* src: Aircraft */
    avlc[alen++] = 0x00;                                        /* I-frame */
    avlc[alen++] = 0xFF; avlc[alen++] = 0xFF; avlc[alen++] = 0x01; /* ACARS SOH */
    const char *ac = "2.F-VDL2\x15" "H1" "1" "\x02" "M02AAF2026POS N48.856 E002.352\x03";
    for (int i = 0; ac[i]; i++)
        avlc[alen++] = (uint8_t)ac[i];
    uint16_t fcs = (uint16_t)~hdlc_crc16(avlc, alen);
    avlc[alen++] = (uint8_t)(fcs & 0xFF);
    avlc[alen++] = (uint8_t)(fcs >> 8);

    /* 2. HDLC bit-stuff into tx_bits */
    uint8_t tx_bits[2048];
    int nbits = 0;
    const uint8_t flag = 0x7E;
    for (int b = 0; b < 8; b++)
        tx_bits[nbits++] = (uint8_t)((flag >> b) & 1u);
    int ones = 0;
    for (int i = 0; i < alen; i++) {
        for (int b = 0; b < 8; b++) {
            uint8_t bit = (uint8_t)((avlc[i] >> b) & 1u);
            tx_bits[nbits++] = bit;
            if (bit) {
                if (++ones == 5) {
                    tx_bits[nbits++] = 0;
                    ones = 0;
                }
            } else {
                ones = 0;
            }
        }
    }
    for (int b = 0; b < 8; b++)
        tx_bits[nbits++] = (uint8_t)((flag >> b) & 1u);

    /* 3. Pack into 1 shortened RS(255,249) block and compute FEC */
    uint32_t dlen_bits = (uint32_t)nbits;
    uint32_t dlen_oct = (dlen_bits + 7u) / 8u;
    int nfec = get_fec_octetcount(dlen_oct);
    uint8_t blk[RS_N];
    memset(blk, 0, sizeof blk);
    for (uint32_t i = 0; i < dlen_bits; i++)
        blk[i / 8] |= (uint8_t)(tx_bits[i] << (i % 8));
    rs_encode_block(blk);

    /* Inject 1 deliberate byte error to prove RS(255,249) error correction works! */
    blk[10] ^= 0x5Au;

    /* 4. Build 25-bit header (3 reserved=0 + 17 bit-reversed len + 5 FEC parity) */
    uint32_t hdr = rev_bits(dlen_bits, TRLEN) << HDRFECLEN;
    uint32_t hp = 0;
    for (int r = 0; r < HDRFECLEN; r++)
        hp |= (uint32_t)parity32(hdr & hdr_H[r]) << (HDRFECLEN - 1 - r);
    hdr |= hp;

    /* 5. Assemble burst bits (header + data + fec), scramble with LFSR 0x6959 */
    uint8_t bbits[3072];
    int blen = 0;
    for (int i = HEADER_BITS - 1; i >= 0; i--)
        bbits[blen++] = (uint8_t)((hdr >> i) & 1u);
    for (uint32_t i = 0; i < dlen_oct; i++)
        for (int k = 0; k < 8; k++)
            bbits[blen++] = (uint8_t)((blk[i] >> k) & 1u);
    for (int i = 0; i < nfec; i++)
        for (int k = 0; k < 8; k++)
            bbits[blen++] = (uint8_t)((blk[RS_K + i] >> k) & 1u);
    while (blen % 3)
        bbits[blen++] = 0;

    uint16_t slfsr = LFSR_IV;
    for (int i = 0; i < blen; i++) {
        uint8_t lb = (uint8_t)(((slfsr >> 0) ^ (slfsr >> 14)) & 1u);
        slfsr = (uint16_t)((slfsr >> 1) | ((uint16_t)lb << 14));
        bbits[i] ^= lb;
    }

    /* 6. Modulate ICAO Annex 10 raised-cosine (alpha=0.6) D8PSK I/Q at 24 kHz (+300 Hz CFO) */
    int n_syms = PREAMBLE_SYMS + blen / 3;
    float sym_i[1024], sym_q[1024];
    for (int i = 0; i < PREAMBLE_SYMS; i++) {
        sym_i[i] = vm_cos(pr_phase[i]);
        sym_q[i] = vm_sin(pr_phase[i]);
    }
    float cur_phi = pr_phase[PREAMBLE_SYMS - 1];
    for (int s = 0; s < blen / 3; s++) {
        uint8_t bits3 = (uint8_t)((bbits[3 * s] << 2) | (bbits[3 * s + 1] << 1) | bbits[3 * s + 2]);
        cur_phi = wrap_pi(cur_phi + (float)gray_enc[bits3] * (PI_F / 4.0f));
        sym_i[PREAMBLE_SYMS + s] = vm_cos(cur_phi);
        sym_q[PREAMBLE_SYMS + s] = vm_sin(cur_phi);
    }

    uint32_t before_acars = vdl2_stats.acars_ok;
    uint32_t before_fixed = vdl2_stats.rs_fixed;
    vdl2_rx_start();

    int16_t iq[128];
    int qn = 0;
    memset(iq, 0, sizeof iq);
    vdl2_rx_feed(iq, 32);

    /* Raised-cosine pulse shaping (alpha = 0.6, span +-4 symbols) */
    const float alpha = 0.6f;
    int total_samples = (int)((float)n_syms * VDL2_SPS) + 16;
    float cfo_per_samp = TWO_PI_F * 300.0f / VDL2_FS;   /* +300 Hz offset test */
    for (int n = -8; n < total_samples; n++) {
        float t_sym = (float)n / VDL2_SPS;
        int c = (int)(t_sym >= 0.0f ? t_sym + 0.5f : t_sym - 0.5f);
        float re = 0.0f, im = 0.0f;
        for (int s = c - 4; s <= c + 4; s++) {
            if (s < 0 || s >= n_syms)
                continue;
            float dt = t_sym - (float)s;
            float h;
            if (dt < 1e-5f && dt > -1e-5f) {
                h = 1.0f;
            } else {
                float p = PI_F * dt;
                float denom = 1.0f - (2.0f * alpha * dt) * (2.0f * alpha * dt);
                float sinc = vm_sin(p) / p;
                if (denom < 1e-4f && denom > -1e-4f)
                    h = (PI_F * 0.25f) * (vm_sin(PI_F / (2.0f * alpha)) / (PI_F / (2.0f * alpha)));
                else
                    h = sinc * vm_cos(alpha * p) / denom;
            }
            re += h * sym_i[s];
            im += h * sym_q[s];
        }
        float rot = cfo_per_samp * (float)n + 0.7f;
        float cr = vm_cos(rot), sr = vm_sin(rot);
        float oi = re * cr - im * sr;
        float oq = re * sr + im * cr;
        iq[qn++] = (int16_t)(9000.0f * oi);
        iq[qn++] = (int16_t)(9000.0f * oq);
        if (qn >= 128) {
            vdl2_rx_feed(iq, qn);
            qn = 0;
        }
    }
    if (qn > 0)
        vdl2_rx_feed(iq, qn);
    memset(iq, 0, sizeof iq);
    vdl2_rx_feed(iq, 32);

    if (vdl2_stats.acars_ok != before_acars + 1)
        return -1;
    if (vdl2_stats.rs_fixed <= before_fixed)
        return -2;
    struct acars_msg m;
    if (!acars_msg_get(0, &m))
        return -3;
    if (m.icao != 0x394A01u || !m.has_pos)
        return -4;
    return 0;
}
