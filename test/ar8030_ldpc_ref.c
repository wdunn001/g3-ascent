/*
 * IEEE 802.16e QC-LDPC reference for host tests.
 *
 * The syndrome is written out here from H·c = 0, and the encoder solves it with the standard's
 * dual diagonal. The base matrices hold the same entries as service/ar8030_ldpc.c and nothing
 * here checks them against the standard: a shared transcription error would not be caught.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_ldpc_ref.h"

#include <string.h>

/* IEEE 802.16e base matrices: rate 1/2 (12×24), 3/4-B (6×24), 2/3-A (8×24); -1 = absent. */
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

static const ar8030_ldpc_ref_mat k_codes[3] = {
    { 12, k_ieee_r12 }, { 6, k_ieee_r34 }, { 8, k_ieee_r23 },
};

const ar8030_ldpc_ref_mat *ar8030_ldpc_ref_code(ar8030_ldpc_rate rate) {
    return &k_codes[rate];
}

void ar8030_ldpc_ref_syndrome(const ar8030_ldpc_ref_mat *code, const uint8_t bits[AR8030_LDPC_N],
                              uint8_t out[AR8030_LDPC_CHECKS]) {
    for (int r = 0; r < code->rows; r++) {
        uint8_t sum[AR8030_LDPC_Z];
        memset(sum, 0, sizeof sum);
        for (int c = 0; c < AR8030_LDPC_COLS; c++) {
            const int8_t sh = code->base[r][c];
            if (sh < 0) continue;
            const uint8_t *col = bits + c * AR8030_LDPC_Z;
            for (int i = 0; i < AR8030_LDPC_Z; i++) {
                const int at = (i + sh) % AR8030_LDPC_Z;
                sum[i] ^= col[at] & 1u;
            }
        }
        memcpy(out + r * AR8030_LDPC_Z, sum, (size_t)AR8030_LDPC_Z);
    }
}

int ar8030_ldpc_ref_syndrome_fails(const ar8030_ldpc_ref_mat *code, const uint8_t bits[AR8030_LDPC_N],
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

void ar8030_ldpc_ref_encode(const ar8030_ldpc_ref_mat *code, uint8_t word[AR8030_LDPC_N]) {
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
            word[k + (r + 1) * AR8030_LDPC_Z + i] =
                (uint8_t)((sum[r * AR8030_LDPC_Z + i] & 1u) ^ (r ? word[k + r * AR8030_LDPC_Z + i] : 0u));
        }
    }
}
