/*
 * DMR AMBE+2 frame layer: 72 channel bits <-> 49 vocoder bits (py/ambe_frame.py).
 * C0: Golay(24,12) (fr[0][0] overall parity, even), C1: Golay(23,12) XOR a PN sequence seeded by C0's data,
 * C2 11 bits, C3 14 bits; interleaved as dsd's rW/rX/rY/rZ.
 */
#include "ambe.h"

static const uint8_t W[36] = {0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 2, 0, 2, 0, 2,
                              0, 2, 0, 2, 0, 2, 0, 2};
static const uint8_t X[36] = {23, 10, 22, 9, 21, 8, 20, 7, 19, 6, 18, 5, 17, 4, 16, 3, 15, 2, 14, 1, 13, 0, 12, 10,
                              11, 9, 10, 8, 9, 7, 8, 6, 7, 5, 6, 4};
static const uint8_t Y[36] = {0, 2, 0, 2, 0, 2, 0, 2, 0, 3, 0, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3,
                              1, 3, 1, 3, 1, 3, 1, 3};
static const uint8_t Z[36] = {5, 3, 4, 2, 3, 1, 2, 0, 1, 13, 0, 12, 22, 11, 21, 10, 20, 9, 19, 8, 18, 7, 17, 6,
                              16, 5, 15, 4, 14, 3, 13, 2, 12, 1, 11, 0};

/* Golay(23,12) parity of each data bit, data MSB first (mbelib golayGenerator) */
static const uint16_t GOLAY_GEN[12] = {0x63a, 0x31d, 0x7b4, 0x3da, 0x1ed, 0x6cc, 0x366, 0x1b3, 0x6e3, 0x54b, 0x49f,
                                       0x475};

/* the B_BITS of py/ambe_decoder.py: where b0..b8 sit, MSB first */
static const uint8_t B_LEN[9] = {7, 5, 5, 9, 7, 5, 4, 4, 3};
static const uint8_t B_BITS[9][9] = {
    {0, 1, 2, 3, 37, 38, 39},
    {4, 5, 6, 7, 35},
    {8, 9, 10, 11, 36},
    {12, 13, 14, 15, 16, 17, 18, 19, 43},
    {20, 21, 22, 23, 40, 41, 42},
    {24, 25, 26, 27, 44},
    {28, 29, 30, 45},
    {31, 32, 33, 46},
    {34, 47, 48},
};

static uint16_t golay23_parity(uint16_t data)
{
    uint16_t p = 0;
    for (int i = 0; i < 12; i++) {
        if (data & (0x800 >> i)) {
            p ^= GOLAY_GEN[i];
        }
    }
    return p;
}

static uint32_t golay23_encode(uint16_t data)
{
    return ((uint32_t)data << 11) | golay23_parity(data);
}

static int popcount(uint32_t v)
{
    int n = 0;
    for (; v; v &= v - 1) {
        n++;
    }
    return n;
}

/* The code is perfect: each of the 2048 syndromes belongs to exactly one error pattern of weight <= 3 */
static uint32_t golay_err[2048];
static int golay_ready;

static void golay_add(uint32_t e)
{
    golay_err[golay23_parity((uint16_t)(e >> 11)) ^ (e & 0x7FF)] = e;
}

static void golay_init(void)
{
    golay_add(0);
    for (int a = 0; a < 23; a++) {
        golay_add(1u << a);
        for (int b = a + 1; b < 23; b++) {
            golay_add((1u << a) | (1u << b));
            for (int c = b + 1; c < 23; c++) {
                golay_add((1u << a) | (1u << b) | (1u << c));
            }
        }
    }
    golay_ready = 1;
}

static uint16_t golay23_decode(uint32_t block, int *errs)
{
    if (!golay_ready) {
        golay_init();
    }
    uint32_t e = golay_err[golay23_parity((uint16_t)(block >> 11)) ^ (block & 0x7FF)];
    *errs += popcount(e);
    return (uint16_t)((block ^ e) >> 11);
}

/* The 23 bits XOR-ed onto C1, for fr[1][22] down to fr[1][0] */
static void pn(uint16_t seed12, uint8_t out[23])
{
    uint32_t pr = 16u * seed12;
    for (int i = 0; i < 23; i++) {
        pr = (173 * pr + 13849) & 0xFFFF;
        out[i] = (uint8_t)(pr >> 15);
    }
}

/* the 49 bits -> fr (C0 Golay(24,12), C1 Golay(23,12) XOR the PN of C0's data, C2, C3) */
static void encode_fr(const uint8_t d49[49], uint8_t fr[4][24])
{
    uint16_t c0 = 0, c1 = 0;
    for (int i = 0; i < 12; i++) {
        c0 = (uint16_t)((c0 << 1) | d49[i]);
        c1 = (uint16_t)((c1 << 1) | d49[12 + i]);
    }
    uint32_t g0 = golay23_encode(c0), g1 = golay23_encode(c1);
    int par = 0;
    for (int j = 1; j <= 23; j++) {
        fr[0][j] = (g0 >> (j - 1)) & 1;
        par ^= fr[0][j];
    }
    fr[0][0] = (uint8_t)par;
    for (int j = 0; j <= 22; j++) {
        fr[1][j] = (g1 >> j) & 1;
    }
    uint8_t p[23];
    pn(c0, p);
    for (int k = 0; k < 23; k++) {
        fr[1][22 - k] ^= p[k];
    }
    for (int i = 0; i < 11; i++) {
        fr[2][10 - i] = d49[24 + i];
    }
    for (int i = 0; i < 14; i++) {
        fr[3][13 - i] = d49[35 + i];
    }
}

void ambe_encode_frame(const uint8_t d49[49], uint8_t out9[9])
{
    uint8_t fr[4][24] = {{0}};
    encode_fr(d49, fr);
    for (int i = 0; i < 9; i++) {
        out9[i] = 0;
    }
    for (int i = 0; i < 36; i++) {
        int b0 = fr[W[i]][X[i]], b1 = fr[Y[i]][Z[i]];
        out9[(2 * i) >> 3] |= (uint8_t)(b0 << (7 - ((2 * i) & 7)));
        out9[(2 * i + 1) >> 3] |= (uint8_t)(b1 << (7 - ((2 * i + 1) & 7)));
    }
}

/* fr (deinterleaved) -> the 49 bits; returns the bit errors corrected in C0 and C1 */
static int decode_fr(uint8_t fr[4][24], uint8_t d49[49])
{
    int errs = 0;
    uint32_t v = 0;
    for (int j = 23; j >= 1; j--) {
        v = (v << 1) | fr[0][j];
    }
    uint16_t c0 = golay23_decode(v, &errs);
    uint8_t p[23];
    pn(c0, p);
    for (int k = 0; k < 23; k++) {
        fr[1][22 - k] ^= p[k];
    }
    v = 0;
    for (int j = 22; j >= 0; j--) {
        v = (v << 1) | fr[1][j];
    }
    uint16_t c1 = golay23_decode(v, &errs);
    for (int i = 0; i < 12; i++) {
        d49[i] = (c0 >> (11 - i)) & 1;
        d49[12 + i] = (c1 >> (11 - i)) & 1;
    }
    for (int i = 0; i < 11; i++) {
        d49[24 + i] = fr[2][10 - i];
    }
    for (int i = 0; i < 14; i++) {
        d49[35 + i] = fr[3][13 - i];
    }
    return errs;
}

int ambe_decode_frame(const uint8_t in9[9], uint8_t d49[49])
{
    uint8_t fr[4][24] = {{0}};
    for (int i = 0; i < 36; i++) {
        fr[W[i]][X[i]] = (in9[(2 * i) >> 3] >> (7 - ((2 * i) & 7))) & 1;
        fr[Y[i]][Z[i]] = (in9[(2 * i + 1) >> 3] >> (7 - ((2 * i + 1) & 7))) & 1;
    }
    return decode_fr(fr, d49);
}

/* Motorola MotoTRBO Basic Privacy key table (keys 1..255, DSD-FME / C62 verified) */
static const uint16_t BP_KEYS[255] = {
    0x1F00, 0xE300, 0xFC00, 0x2503, 0x3A03, 0xC603, 0xD903, 0x4A05, 0x5505, 0xA905,
    0xB605, 0x6F06, 0x7006, 0x8C06, 0x9306, 0x2618, 0x3918, 0xC518, 0xDA18, 0x031B,
    0x1C1B, 0xE01B, 0xFF1B, 0x6C1D, 0x731D, 0x8F1D, 0x901D, 0x491E, 0x561E, 0xAA1E,
    0xB51E, 0x4B28, 0x5428, 0xA828, 0xB728, 0x6E2B, 0x712B, 0x8D2B, 0x922B, 0x012D,
    0x1E2D, 0xE22D, 0xFD2D, 0x242E, 0x3B2E, 0xC72E, 0xD82E, 0x6D30, 0x7230, 0x8E30,
    0x9130, 0x4833, 0x5733, 0xAB33, 0xB433, 0x2735, 0x3835, 0xC435, 0xDB35, 0x0236,
    0x1D36, 0xE136, 0xFE36, 0x2B49, 0x3449, 0xC849, 0xD749, 0x0E4A, 0x114A, 0xED4A,
    0xF24A, 0x614C, 0x7E4C, 0x824C, 0x9D4C, 0x444F, 0x5B4F, 0xA74F, 0xB84F, 0x0D51,
    0x1251, 0xEE51, 0xF151, 0x2852, 0x3752, 0xCB52, 0xD452, 0x4754, 0x5854, 0xA454,
    0xBB54, 0x6257, 0x7D57, 0x8157, 0x9E57, 0x6061, 0x7F61, 0x8361, 0x9C61, 0x4562,
    0x5A62, 0xA662, 0xB962, 0x2A64, 0x3564, 0xC964, 0xD664, 0x0F67, 0x1067, 0xEC67,
    0xF367, 0x4679, 0x5979, 0xA579, 0xBA79, 0x637A, 0x7C7A, 0x807A, 0x9F7A, 0x0C7C,
    0x137C, 0xEF7C, 0xF07C, 0x297F, 0x367F, 0xCA7F, 0xD57F, 0x4D89, 0x5289, 0xAE89,
    0xB189, 0x688A, 0x778A, 0x8B8A, 0x948A, 0x078C, 0x188C, 0xE48C, 0xFB8C, 0x228F,
    0x3D8F, 0xC18F, 0xDE8F, 0x6B91, 0x7491, 0x8891, 0x9791, 0x4E92, 0x5192, 0xAD92,
    0xB292, 0x2194, 0x3E94, 0xC294, 0xDD94, 0x0497, 0x1B97, 0xE797, 0xF897, 0x06A1,
    0x19A1, 0xE5A1, 0xFAA1, 0x23A2, 0x3CA2, 0xC0A2, 0xDFA2, 0x4CA4, 0x53A4, 0xAFA4,
    0xB0A4, 0x69A7, 0x76A7, 0x8AA7, 0x95A7, 0x20B9, 0x3FB9, 0xC3B9, 0xDCB9, 0x05BA,
    0x1ABA, 0xE6BA, 0xF9BA, 0x6ABC, 0x75BC, 0x89BC, 0x96BC, 0x4FBF, 0x50BF, 0xACBF,
    0xB3BF, 0x66C0, 0x79C0, 0x85C0, 0x9AC0, 0x43C3, 0x5CC3, 0xA0C3, 0xBFC3, 0x2CC5,
    0x33C5, 0xCFC5, 0xD0C5, 0x09C6, 0x16C6, 0xEAC6, 0xF5C6, 0x84D0, 0x85DF, 0x8AD3,
    0x8BDC, 0xB6D5, 0xB7DA, 0xB8D6, 0xB9D9, 0xD0DA, 0xD1D5, 0xDED9, 0xDFD6, 0xE2DF,
    0xE3D0, 0xECDC, 0xEDD3, 0x2DE8, 0x32E8, 0xCEE8, 0xD1E8, 0x08EB, 0x17EB, 0xEBEB,
    0xF4EB, 0x67ED, 0x78ED, 0x84ED, 0x9BED, 0x42EE, 0x5DEE, 0xA1EE, 0xBEEE, 0x0BF0,
    0x14F0, 0xE8F0, 0xF7F0, 0x2EF3, 0x31F3, 0xCDF3, 0xD2F3, 0x41F5, 0x5EF5, 0xA2F5,
    0xBDF5, 0x64F6, 0x7BF6, 0x87F6, 0x98F6
};

void ambe_dmr_bp_apply(uint8_t key_id, uint8_t d49[49])
{
    if (key_id == 0)
        return;
    uint64_t k = BP_KEYS[(unsigned)(key_id - 1u)];
    k = ((k & 0xFF0FULL) << 32) | (k << 16) | k;
    for (int n = 0; n < 48; n++)
        d49[n] ^= (uint8_t)((k >> (47 - n)) & 1u);
}

void ambe_dmr_bp_frame9(uint8_t key_id, uint8_t frame9[9])
{
    uint8_t d49[49];

    if (key_id == 0)
        return;
    ambe_decode_frame(frame9, d49);
    ambe_dmr_bp_apply(key_id, d49);
    ambe_encode_frame(d49, frame9);
}

/* D-STAR's interleave: air bit i (each byte LSB first) is fr[DSTAR_W[i]][DSTAR_X[i]]. From dsd's dstar_const.h
   (dW, dX; Copyright (C) 2010 DSD Author, ISC licence: permission to use, copy, modify, and/or distribute with or
   without fee, provided that the copyright notice and this permission notice appear in all copies; THE SOFTWARE IS
   PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES) */
static const uint8_t DSTAR_W[72] = {0, 0, 3, 2, 1, 1, 0, 0, 1, 1, 0, 0, 3, 2, 1, 1, 3, 2, 1, 1, 0, 0, 3, 2,
                                    0, 0, 3, 2, 1, 1, 0, 0, 1, 1, 0, 0, 3, 2, 1, 1, 3, 2, 1, 1, 0, 0, 3, 2,
                                    0, 0, 3, 2, 1, 1, 0, 0, 1, 1, 0, 0, 3, 2, 1, 1, 3, 3, 2, 1, 0, 0, 3, 3};
static const uint8_t DSTAR_X[72] = {10, 22, 11, 9,  10, 22, 11, 23, 8,  20, 9,  21, 10, 8,  9,  21, 8,  6,
                                    7,  19, 8,  20, 9,  7,  6,  18, 7,  5,  6,  18, 7,  19, 4,  16, 5,  17,
                                    6,  4,  5,  17, 4,  2,  3,  15, 4,  16, 5,  3,  2,  14, 3,  1,  2,  14,
                                    3,  15, 0,  12, 1,  13, 2,  0,  1,  13, 0,  12, 10, 11, 0,  12, 1,  13};

/* D-STAR's C1 is a Golay(24,12) word: its 24th bit, the even parity of the 23 before the PN, XOR the PN's 24th bit,
   sits where DMR has C2's first bit (fr[2][10], d49[24]: mbelib's "bit 24 not used"). Checked on ircDDBGateway's
   frames (2444 of 2444); MMDVMHost counts it in its BER (regenerateDStar()) */
static uint8_t dstar_c1_parity(const uint8_t d49[49])
{
    uint16_t c0 = 0, c1 = 0;
    for (int i = 0; i < 12; i++) {
        c0 = (uint16_t)((c0 << 1) | d49[i]);
        c1 = (uint16_t)((c1 << 1) | d49[12 + i]);
    }
    uint32_t pr = 16u * c0;
    for (int i = 0; i < 24; i++) { /* the PN's 24th value */
        pr = (173 * pr + 13849) & 0xFFFF;
    }
    return (uint8_t)((__builtin_popcount(golay23_encode(c1)) & 1) ^ (pr >> 15));
}

void ambe_dstar_encode_frame(const uint8_t d49[49], uint8_t out9[9])
{
    uint8_t fr[4][24] = {{0}};
    encode_fr(d49, fr);
    fr[2][10] = dstar_c1_parity(d49);
    for (int i = 0; i < 9; i++) {
        out9[i] = 0;
    }
    for (int i = 0; i < 72; i++) {
        out9[i >> 3] |= (uint8_t)(fr[DSTAR_W[i]][DSTAR_X[i]] << (i & 7));
    }
}

int ambe_dstar_decode_frame(const uint8_t in9[9], uint8_t d49[49])
{
    uint8_t fr[4][24] = {{0}};
    for (int i = 0; i < 72; i++) {
        fr[DSTAR_W[i]][DSTAR_X[i]] = (in9[i >> 3] >> (i & 7)) & 1;
    }
    int errs = decode_fr(fr, d49);
    return errs + (dstar_c1_parity(d49) != d49[24]); /* C1's 24th bit, as MMDVMHost counts it */
}

void ambe_unpack_b(const uint8_t d49[49], int b[9])
{
    for (int f = 0; f < 9; f++) {
        int v = 0;
        for (int i = 0; i < B_LEN[f]; i++) {
            v = (v << 1) | d49[B_BITS[f][i]];
        }
        b[f] = v;
    }
}

void ambe_pack_b(const int b[9], uint8_t d49[49])
{
    for (int f = 0; f < 9; f++) {
        int n = B_LEN[f];
        for (int i = 0; i < n; i++) {
            d49[B_BITS[f][i]] = (uint8_t)((b[f] >> (n - 1 - i)) & 1);
        }
    }
}
