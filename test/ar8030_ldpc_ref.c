/*
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_ldpc_ref.h"

#include <string.h>

/* IEEE 802.16e base matrices (WiMAX), rate 1/2 (12x24), 3/4-B (6x24), 2/3-A (8x24); -1 = absent block. */
static const int8_t k_ieee_r12[12][AR8030_LDPC_COLS] = {
    {-1, 94, 73, -1, -1, -1, -1, -1, 55, 83, -1, -1,  7,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
    {-1, 27, -1, -1, -1, 22, 79,  9, -1, -1, -1, 12, -1,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1},
    {-1, -1, -1, 24, 22, 81, -1, 33, -1, -1, -1,  0, -1, -1,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1},
    {61, -1, 47, -1, -1, -1, -1, -1, 65, 25, -1, -1, -1, -1, -1,  0,  0, -1, -1, -1, -1, -1, -1, -1},
    {-1, -1, 39, -1, -1, -1, 84, -1, -1, 41, 72, -1, -1, -1, -1, -1,  0,  0, -1, -1, -1, -1, -1, -1},
    {-1, -1, -1, -1, 46, 40, -1, 82, -1, -1, -1, 79,  0, -1, -1, -1, -1,  0,  0, -1, -1, -1, -1, -1},
    {-1, -1, 95, 53, -1, -1, -1, -1, -1, 14, 18, -1, -1, -1, -1, -1, -1, -1,  0,  0, -1, -1, -1, -1},
    {-1, 11, 73, -1, -1, -1,  2, -1, -1, 47, -1, -1, -1, -1, -1, -1, -1, -1, -1,  0,  0, -1, -1, -1},
    {12, -1, -1, -1, 83, 24, -1, 43, -1, -1, -1, 51, -1, -1, -1, -1, -1, -1, -1, -1,  0,  0, -1, -1},
    {-1, -1, -1, -1, -1, 94, -1, 59, -1, -1, 70, 72, -1, -1, -1, -1, -1, -1, -1, -1, -1,  0,  0, -1},
    {-1, -1,  7, 65, -1, -1, -1, -1, 39, 49, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,  0,  0},
    {43, -1, -1, -1, -1, 66, -1, 41, -1, -1, -1, 26,  7, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,  0},
};

static const int8_t k_ieee_r34[6][AR8030_LDPC_COLS] = {
    {-1, 81, -1, 28, -1, -1, 14, 25, 17, -1, -1, 85, 29, 52, 78, 95, 22, 92,  0,  0, -1, -1, -1, -1},
    {42, -1, 14, 68, 32, -1, -1, -1, -1, 70, 43, 11, 36, 40, 33, 57, 38, 24, -1,  0,  0, -1, -1, -1},
    {-1, -1, 20, -1, -1, 63, 39, -1, 70, 67, -1, 38,  4, 72, 47, 29, 60,  5, 80, -1,  0,  0, -1, -1},
    {64,  2, -1, -1, 63, -1, -1,  3, 51, -1, 81, 15, 94,  9, 85, 36, 14, 19, -1, -1, -1,  0,  0, -1},
    {-1, 53, 60, 80, -1, 26, 75, -1, -1, -1, -1, 86, 77,  1,  3, 72, 60, 25, -1, -1, -1, -1,  0,  0},
    {77, -1, -1, -1, 15, 28, -1, 35, -1, 72, 30, 68, 85, 84, 26, 64, 11, 89,  0, -1, -1, -1, -1,  0},
};

static const int8_t k_ieee_r23[8][AR8030_LDPC_COLS] = {
    { 3,  0, -1, -1,  2,  0, -1,  3,  7, -1,  1,  1, -1, -1, -1, -1,  1,  0, -1, -1, -1, -1, -1, -1},
    {-1, -1,  1, -1, 36, -1, -1, 34, 10, -1, -1, 18,  2, -1,  3,  0, -1,  0,  0, -1, -1, -1, -1, -1},
    {-1, -1, 12,  2, -1, 15, -1, 40, -1,  3, -1, 15, -1,  2, 13, -1, -1, -1,  0,  0, -1, -1, -1, -1},
    {-1, -1, 19, 24, -1,  3,  0, -1,  6, -1, 17, -1, -1, -1,  8, 39, -1, -1, -1,  0,  0, -1, -1, -1},
    {20, -1,  6, -1, -1, 10, 29, -1, -1, 28, -1, 14, -1, 38, -1, -1,  0, -1, -1, -1,  0,  0, -1, -1},
    {-1, -1, 10, -1, 28, 20, -1, -1,  8, -1, 36, -1,  9, -1, 21, 45, -1, -1, -1, -1, -1,  0,  0, -1},
    {35, 25, -1, 37, -1, 21, -1, -1,  5, -1, -1,  0, -1,  4, 20, -1, -1, -1, -1, -1, -1, -1,  0,  0},
    {-1,  6,  6, -1, -1, -1,  4, -1, 14, 30, -1,  3, 36, -1, 14, -1,  1, -1, -1, -1, -1, -1, -1,  0},
};

static const ar8030_ldpc_ref_code k_codes[3] = {
    { 12, k_ieee_r12 }, { 6, k_ieee_r34 }, { 8, k_ieee_r23 },
};

const ar8030_ldpc_ref_code *ar8030_ldpc_ref_code(ar8030_ldpc_rate rate) {
    return &k_codes[rate];
}

void ar8030_ldpc_ref_syndrome(const ar8030_ldpc_ref_code *code, const uint8_t bits[AR8030_LDPC_N],
                              uint8_t out[AR8030_LDPC_CHECKS]) {
    uint8_t twice[AR8030_LDPC_COLS][2 * AR8030_LDPC_Z];
    for (int c = 0; c < AR8030_LDPC_COLS; c++) {
        memcpy(twice[c], bits + c * AR8030_LDPC_Z, (size_t)AR8030_LDPC_Z);
        memcpy(twice[c] + AR8030_LDPC_Z, bits + c * AR8030_LDPC_Z, (size_t)AR8030_LDPC_Z);
    }
    for (int r = 0; r < code->rows; r++) {
        uint8_t sum[AR8030_LDPC_Z];
        memset(sum, 0, sizeof sum);
        for (int c = 0; c < AR8030_LDPC_COLS; c++) {
            const int8_t sh = code->base[r][c];
            if (sh < 0) continue;
            const uint8_t *turned = twice[c] + sh;
            for (int i = 0; i < AR8030_LDPC_Z; i++) sum[i] ^= turned[i] & 1u;
        }
        memcpy(out + r * AR8030_LDPC_Z, sum, (size_t)AR8030_LDPC_Z);
    }
}

int ar8030_ldpc_ref_syndrome_fails(const ar8030_ldpc_ref_code *code, const uint8_t bits[AR8030_LDPC_N],
                                   const uint8_t *target, uint8_t *out_sum) {
    uint8_t sum[AR8030_LDPC_CHECKS];
    ar8030_ldpc_ref_syndrome(code, bits, sum);
    int failing = 0;
    for (int r = 0; r < code->rows; r++) {
        for (int i = 0; i < AR8030_LDPC_Z; i++) {
            const int idx = r * AR8030_LDPC_Z + i;
            sum[idx] &= 1u;
            if (out_sum) out_sum[idx] = sum[idx];
            const uint8_t exp = target ? (uint8_t)(target[idx] & 1u) : 0u;
            failing += (int)(sum[idx] ^ exp);
        }
    }
    return failing;
}

static void xor_rot_z96(uint8_t *dst, const uint8_t *src, int shift) {
    const int rem = AR8030_LDPC_Z - shift;
    for (int i = 0; i < rem; i++) dst[i] ^= src[i + shift] & 1u;
    for (int i = rem; i < AR8030_LDPC_Z; i++) dst[i] ^= src[i - rem] & 1u;
}

void ar8030_ldpc_ref_encode_r12(const uint8_t info[AR8030_LDPC_K], uint8_t codeword[AR8030_LDPC_N]) {
    uint8_t s[AR8030_LDPC_ROWS][AR8030_LDPC_Z];
    memset(s, 0, sizeof s);

    for (int i = 0; i < AR8030_LDPC_K; i++) codeword[i] = info[i] & 1u;

    for (int r = 0; r < AR8030_LDPC_ROWS; r++) {
        for (int c = 0; c < 12; c++) {
            const int8_t sh = k_ieee_r12[r][c];
            if (sh >= 0) xor_rot_z96(s[r], codeword + c * AR8030_LDPC_Z, sh);
        }
    }

    uint8_t *p = codeword + AR8030_LDPC_K;
    memset(p, 0, AR8030_LDPC_K);
    for (int r = 0; r < AR8030_LDPC_ROWS; r++) {
        for (int i = 0; i < AR8030_LDPC_Z; i++) p[i] ^= s[r][i];
    }

    memcpy(p + 1 * AR8030_LDPC_Z, s[0], (size_t)AR8030_LDPC_Z);
    xor_rot_z96(p + 1 * AR8030_LDPC_Z, p, 7);

    for (int r = 1; r < AR8030_LDPC_ROWS - 1; r++) {
        uint8_t *prev = p + r * AR8030_LDPC_Z;
        uint8_t *cur = p + (r + 1) * AR8030_LDPC_Z;
        for (int i = 0; i < AR8030_LDPC_Z; i++) cur[i] = (uint8_t)(s[r][i] ^ prev[i]);
        if (r == 5) {
            for (int i = 0; i < AR8030_LDPC_Z; i++) cur[i] ^= p[i];
        }
    }
}

void ar8030_ldpc_ref_encode(const ar8030_ldpc_ref_code *code, uint8_t word[AR8030_LDPC_N]) {
    const int checks = code->rows * AR8030_LDPC_Z;
    const int k = AR8030_LDPC_N - checks;
    uint8_t sum[AR8030_LDPC_CHECKS], unit[AR8030_LDPC_CHECKS];
    uint8_t one[AR8030_LDPC_N];

    memset(word + k, 0, (size_t)checks);
    ar8030_ldpc_ref_syndrome(code, word, sum);

    memset(one, 0, sizeof one);
    one[k] = 1u;
    ar8030_ldpc_ref_syndrome(code, one, unit);

    int left = -1;
    for (int i = 0; i < AR8030_LDPC_Z; i++) {
        int odd = 0;
        for (int r = 0; r < code->rows; r++) odd ^= unit[r * AR8030_LDPC_Z + i] & 1u;
        if (odd) left = i;
    }
    for (int i = 0; i < AR8030_LDPC_Z; i++) {
        for (int r = 0; r < code->rows; r++) {
            word[k + (size_t)((i - left + AR8030_LDPC_Z) % AR8030_LDPC_Z)] ^= sum[r * AR8030_LDPC_Z + i] & 1u;
        }
    }

    ar8030_ldpc_ref_syndrome(code, word, sum);
    for (int r = 0; r + 1 < code->rows; r++) {
        for (int i = 0; i < AR8030_LDPC_Z; i++) {
            uint8_t v = (uint8_t)(sum[r * AR8030_LDPC_Z + i] & 1u);
            if (r != 0) v ^= word[k + r * AR8030_LDPC_Z + i];
            /* Rate 1/2 only: row 5 also XORs p0 (IEEE 802.16e dual-diagonal at col 12). */
            if (r == 5 && code->rows == AR8030_LDPC_ROWS) v ^= word[k + i];
            word[k + (r + 1) * AR8030_LDPC_Z + i] = v & 1u;
        }
    }
}

void ar8030_ldpc_ref_encode_short(const uint8_t *info, int n, int z, uint8_t *parity) {
    uint8_t sum[AR8030_LDPC_ROWS][AR8030_LDPC_Z] = { { 0 } };
    memset(parity, 0, (size_t)(AR8030_LDPC_ROWS * z));

    for (int r = 0; r < AR8030_LDPC_ROWS; r++) {
        for (int c = 0; c * z < n; c++) {
            const int8_t sh = k_ieee_r12[r][c];
            if (sh < 0) continue;
            const int rot = (sh * z) / AR8030_LDPC_Z;
            for (int i = 0; i < z; i++) {
                const int at = c * z + (i + rot) % z;
                if (at < n) sum[r][i] ^= info[at] & 1u;
            }
        }
        for (int i = 0; i < z; i++) parity[i] ^= sum[r][i];
    }
    for (int r = 0; r + 1 < AR8030_LDPC_ROWS; r++) {
        uint8_t *next = parity + (r + 1) * z;
        for (int i = 0; i < z; i++) {
            const uint8_t p0rot = parity[(i + (7 * z) / AR8030_LDPC_Z) % z];
            const uint8_t p0 = (r != 0) ? parity[r * z + i] : p0rot;
            next[i] = (uint8_t)(sum[r][i] ^ p0 ^ (r == 5 ? parity[i] : 0u));
        }
    }
}

void ar8030_ldpc_ref_turns(const ar8030_ldpc_ref_code *code, int turn[AR8030_LDPC_COLS]) {
    for (int r = 0; r < code->rows; r++) {
        for (int c = 0; c < AR8030_LDPC_COLS; c++) {
            if (code->base[r][c] >= 0) turn[c] = code->base[r][c];
        }
    }
}
