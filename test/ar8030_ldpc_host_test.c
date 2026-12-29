/*
 * ar8030_ldpc_host_test.c — host tests for service/ar8030_ldpc.c
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_ldpc_ref.h"
#include "ar8030_phy.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

enum { L = AR8030_LDPC_N, Z = AR8030_LDPC_Z };

/* The turn of the last occupied row in each column of the 802.16e matrices: where a pass leaves it (ar8030_phy.h). */
static const int k_ieee_turns_r12[AR8030_LDPC_COLS] = {
    43, 11,  7, 65, 83, 66,  2, 41, 39, 49, 70, 26,  7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
static const int k_ieee_turns_r34[AR8030_LDPC_COLS] = {
    77, 53, 60, 80, 15, 28, 75, 35, 51, 72, 30, 68, 85, 84, 26, 64, 11, 89, 0, 0, 0, 0, 0, 0,
};
static const int k_ieee_turns_r23[AR8030_LDPC_COLS] = {
    35,  6,  6, 37, 28, 21,  4, 40, 14, 30, 36,  3, 36,  4, 14, 45,  1, 0, 0, 0, 0, 0, 0, 0,
};

static uint32_t lcg(void) {
    static uint32_t s = 0x9e3779b9u;
    s = s * 1664525u + 1013904223u;
    return s;
}

static void fill_info(uint8_t *info, int k, unsigned salt) {
    for (int i = 0; i < k; i++) {
        const uint32_t x = salt + (unsigned)i * 0x9e37u;
        info[i] = (uint8_t)(((x * 73u + 19u) ^ (x >> 3)) & 1u);
    }
}

static int hard_flips(const int16_t llr[L], const uint8_t bits[L]) {
    int n = 0;
    for (int i = 0; i < L; i++) {
        const uint8_t h = (uint8_t)(llr[i] < 0 ? 1u : 0u);
        if ((bits[i] & 1u) != h) n++;
    }
    return n;
}

static void assert_decode_fail(ar8030_ldpc_rate rate, const int16_t llr[L], const uint8_t *target, int max_iters,
                               uint8_t dec[L], int *flips_out) {
    const int ret = ar8030_ldpc_decode_word_at(rate, llr, target, max_iters, dec, flips_out);
    assert(ret > 0);
    assert(ret == ar8030_ldpc_syndrome_at(rate, dec, target, NULL));
    if (flips_out) assert(*flips_out == hard_flips(llr, dec));
}

static void test_checks_and_impl_turns(void) {
    static const struct {
        ar8030_ldpc_rate rate;
        int              checks;
        const int       *ieee_turns;
    } expect[] = {
        { AR8030_LDPC_R12, 1152, k_ieee_turns_r12 },
        { AR8030_LDPC_R34,  576, k_ieee_turns_r34 },
        { AR8030_LDPC_R23,  768, k_ieee_turns_r23 },
    };
    for (size_t i = 0; i < sizeof expect / sizeof expect[0]; i++) {
        assert(ar8030_ldpc_checks(expect[i].rate) == expect[i].checks);
        int impl_turn[AR8030_LDPC_COLS];
        memset(impl_turn, 0x5a, sizeof impl_turn);
        ar8030_ldpc_turns(expect[i].rate, impl_turn);
        for (int c = 0; c < AR8030_LDPC_COLS; c++) {
            assert(impl_turn[c] == expect[i].ieee_turns[c]);
            assert(impl_turn[c] >= 0 && impl_turn[c] < Z);
        }
    }
}

static void llr_from_bits(const uint8_t *bits, int16_t *llr, int16_t mag) {
    for (int i = 0; i < L; i++) llr[i] = bits[i] ? (int16_t)-mag : (int16_t)mag;
}

static void corrupt_llr(int16_t *llr, const uint8_t *truth, int count, unsigned salt) {
    for (int e = 0; e < count; e++) {
        const int at = (int)((salt + (unsigned)e * 71u) % (unsigned)L);
        llr[at] = truth[at] ? (int16_t)9 : (int16_t)-9;
    }
}

static void test_ref_syndrome_matches_impl(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    uint8_t word[L], sum_ref[AR8030_LDPC_CHECKS], sum_impl[AR8030_LDPC_CHECKS];
    uint8_t target[AR8030_LDPC_CHECKS];

    for (int trial = 0; trial < 32; trial++) {
        for (int i = 0; i < L; i++) word[i] = (uint8_t)(lcg() >> 31);
        for (int i = 0; i < AR8030_LDPC_CHECKS; i++) target[i] = (uint8_t)(lcg() >> 30);

        const int fails_ref = ar8030_ldpc_ref_syndrome_fails(code, word, target, sum_ref);
        const int fails_impl = ar8030_ldpc_syndrome_at(rate, word, target, sum_impl);
        assert(fails_ref == fails_impl);
        assert(!memcmp(sum_ref, sum_impl, (size_t)code->rows * Z));

        assert(ar8030_ldpc_ref_syndrome_fails(code, word, NULL, NULL) ==
               ar8030_ldpc_syndrome_at(rate, word, NULL, NULL));

        if (rate == AR8030_LDPC_R12) {
            assert(ar8030_ldpc_syndrome(word, target, sum_impl) == fails_impl);
        }
    }
}

static void test_rotate_boundary_syndrome(void) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(AR8030_LDPC_R12);
    uint8_t word[L];

    for (int c = 0; c < AR8030_LDPC_COLS; c++) {
        for (int pos = 0; pos < Z; pos++) {
            memset(word, 0, sizeof word);
            word[c * Z + pos] = 1u;
            assert(ar8030_ldpc_ref_syndrome_fails(code, word, NULL, NULL) ==
                   ar8030_ldpc_syndrome_at(AR8030_LDPC_R12, word, NULL, NULL));
        }
    }
}

static void test_encode_word_vs_ref(void) {
    uint8_t info[AR8030_LDPC_K], impl[L], ref[L], noisy[L];
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(AR8030_LDPC_R12);

    for (int trial = 0; trial < 24; trial++) {
        memset(ref, 0, sizeof ref);
        for (int i = 0; i < AR8030_LDPC_K; i++) {
            info[i] = (uint8_t)((trial + i * 13) & 3u);
            ref[i] = info[i] & 1u;
        }
        ar8030_ldpc_ref_encode(code, ref);
        ar8030_ldpc_encode_word(info, impl);
        assert(!memcmp(impl, ref, sizeof impl));
        assert(ar8030_ldpc_syndrome(impl, NULL, NULL) == 0);
        assert(ar8030_ldpc_ref_syndrome_fails(code, impl, NULL, NULL) == 0);

        memcpy(noisy, impl, sizeof noisy);
        for (int e = 0; e < 40; e++) noisy[(trial * 17 + e * 31) % L] ^= 1u;
        assert(ar8030_ldpc_syndrome(noisy, NULL, NULL) > 0);
    }
}

static void test_ref_encode_all_rates(void) {
    static const struct { ar8030_ldpc_rate rate; int checks; } tab[] = {
        { AR8030_LDPC_R12, 1152 }, { AR8030_LDPC_R34, 576 }, { AR8030_LDPC_R23, 768 },
    };
    uint8_t word[L];

    for (size_t t = 0; t < sizeof tab / sizeof tab[0]; t++) {
        const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(tab[t].rate);
        const int k = L - tab[t].checks;
        for (int trial = 0; trial < 16; trial++) {
            memset(word, 0, sizeof word);
            fill_info(word, k, (unsigned)(trial + 1u) * 0x1000u);
            ar8030_ldpc_ref_encode(code, word);
            assert(ar8030_ldpc_syndrome_at(tab[t].rate, word, NULL, NULL) == 0);
            assert(ar8030_ldpc_ref_syndrome_fails(code, word, NULL, NULL) == 0);
        }
    }
}

/* H·c = 0 for the short code: blocks of z, every turn of the rate 1/2 matrix scaled to floor(turn * z / 96) (802.16e),
 * the data bits past n being zero. */
static void test_encode_short(void) {
    static const struct { int n; int z; } shapes[] = {
        { 300, 96 }, { 72, 24 }, { 96, 24 }, { 48, 12 }, { 1, 24 }, { AR8030_LDPC_K, 96 },
    };
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(AR8030_LDPC_R12);
    uint8_t info[AR8030_LDPC_K], word[L], cw[L], parity[AR8030_LDPC_K];

    for (size_t s = 0; s < sizeof shapes / sizeof shapes[0]; s++) {
        const int n = shapes[s].n, z = shapes[s].z;
        memset(info, 0, sizeof info);
        for (int i = 0; i < n; i++) info[i] = (uint8_t)((i * i / 7) & 1);
        info[0] = 1u;
        ar8030_ldpc_encode_short(info, n, z, parity);

        memset(cw, 0, sizeof cw);
        memcpy(cw, info, (size_t)n);
        memcpy(cw + 12 * z, parity, (size_t)(12 * z));
        for (int r = 0; r < code->rows; r++) {
            for (int i = 0; i < z; i++) {
                unsigned sum = 0;
                for (int c = 0; c < AR8030_LDPC_COLS; c++) {
                    const int turn = code->base[r][c];
                    if (turn >= 0) sum ^= cw[c * z + (i + turn * z / Z) % z];
                }
                assert(sum == 0u);
            }
        }

        if (n == 300 && z == Z) {
            ar8030_ldpc_encode_word(info, word);
            assert(!memcmp(parity, word + AR8030_LDPC_K, (size_t)AR8030_LDPC_ROWS * z));
        }
    }
}

/* ar8030_phy.h calls the input bits and does not say what other bytes do. Here the lowest bit counts, as in ar8030_ldpc_encode_word():
 * before, parity bits came out as 2 and 3. */
static void test_encode_short_malformed(void) {
    uint8_t raw[AR8030_LDPC_K], bits[AR8030_LDPC_K], got[AR8030_LDPC_K], want[AR8030_LDPC_K];
    for (int i = 0; i < AR8030_LDPC_K; i++) {
        raw[i] = (uint8_t)(lcg() >> 24);
        bits[i] = raw[i] & 1u;
    }
    static const struct { int n, z; } shapes[] = { { AR8030_LDPC_K, 96 }, { 300, 96 }, { 72, 24 } };
    for (size_t s = 0; s < sizeof shapes / sizeof shapes[0]; s++) {
        const size_t size = (size_t)(AR8030_LDPC_ROWS * shapes[s].z);
        ar8030_ldpc_encode_short(raw, shapes[s].n, shapes[s].z, got);
        ar8030_ldpc_encode_short(bits, shapes[s].n, shapes[s].z, want);
        assert(!memcmp(got, want, size));
        for (size_t i = 0; i < size; i++) assert(got[i] <= 1u);
    }
}

static void test_decode_clean_early_exit(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    const int checks = ar8030_ldpc_checks(rate);
    const int k = L - checks;
    uint8_t word[L], dec[L], target[AR8030_LDPC_CHECKS], mask[L];
    int16_t llr[L];

    memset(word, 0, sizeof word);
    fill_info(word, k, 7u);
    ar8030_ldpc_ref_encode(code, word);
    llr_from_bits(word, llr, 40);
    int flips = -1;
    assert(ar8030_ldpc_decode_word_at(rate, llr, NULL, 1, dec, &flips) == 0);
    assert(flips == 0);
    assert(!memcmp(dec, word, sizeof word));

    for (int i = 0; i < L; i++) mask[i] = (uint8_t)(((i * 29 + 5) >> 1) & 1);
    for (int i = 0; i < L; i++) word[i] ^= mask[i];
    (void)ar8030_ldpc_syndrome_at(rate, mask, NULL, target);
    assert(ar8030_ldpc_syndrome_at(rate, word, target, NULL) == 0);
    llr_from_bits(word, llr, 36);
    flips = -1;
    assert(ar8030_ldpc_decode_word_at(rate, llr, target, 3, dec, &flips) == 0);
    assert(flips == 0);
}

static void test_decode_correct_errors(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    const int checks = ar8030_ldpc_checks(rate);
    const int k = L - checks;
    uint8_t word[L], dec[L], target[AR8030_LDPC_CHECKS], mask[L];
    int16_t llr[L];

    for (int round = 0; round < 12; round++) {
        memset(word, 0, sizeof word);
        fill_info(word, k, (unsigned)round * 999u);
        ar8030_ldpc_ref_encode(code, word);
        (void)ar8030_ldpc_syndrome_at(rate, word, NULL, target);

        llr_from_bits(word, llr, 50);
        const int err = rate == AR8030_LDPC_R12 ? 45 : rate == AR8030_LDPC_R34 ? 35 : 40;
        corrupt_llr(llr, word, err, (unsigned)round);
        int flips = 0;
        assert(ar8030_ldpc_decode_word_at(rate, llr, NULL, AR8030_LDPC_MAX_ITERS, dec, &flips) == 0);
        assert(flips == err);
        assert(!memcmp(dec, word, sizeof word));

        if (rate == AR8030_LDPC_R12) {
            assert(ar8030_ldpc_decode_word(llr, NULL, 0, dec, &flips) == 0);
        }

        uint8_t plain[L];
        memcpy(plain, word, sizeof plain);
        for (int i = 0; i < L; i++) mask[i] = (uint8_t)(((i * 31 + round) >> 2) & 1);
        for (int i = 0; i < L; i++) word[i] ^= mask[i];
        (void)ar8030_ldpc_syndrome_at(rate, mask, NULL, target);
        llr_from_bits(word, llr, 48);
        corrupt_llr(llr, word, err / 2 + 3, (unsigned)(round * 17u));
        flips = 0;
        assert(ar8030_ldpc_decode_word_at(rate, llr, target, AR8030_LDPC_MAX_ITERS, dec, &flips) == 0);
        assert(flips == err / 2 + 3);
        assert(!memcmp(dec, word, sizeof word));
        for (int i = 0; i < L; i++) dec[i] ^= mask[i];
        assert(!memcmp(dec, plain, sizeof plain));
    }
}

static void test_decode_iteration_limits(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    const int k = L - ar8030_ldpc_checks(rate);
    uint8_t word[L], dec_a[L], dec_b[L], dec_max[L], dec_zero[L], dec_neg[L];
    int16_t llr[L];

    memset(word, 0, sizeof word);
    fill_info(word, k, 0xdeadbeefu);
    ar8030_ldpc_ref_encode(code, word);
    /* A word the decoder does not solve, on which 11 and 12 passes answer differently: only then does comparing
     * "0 passes" with 12 tell the default from a smaller one. */
    int found = 0;
    for (unsigned salt = 0; salt < 500u && !found; salt++) {
        llr_from_bits(word, llr, 32);
        corrupt_llr(llr, word, 200 + (int)salt, salt);
        const int at12 = ar8030_ldpc_decode_word_at(rate, llr, NULL, AR8030_LDPC_MAX_ITERS, dec_max, NULL);
        (void)ar8030_ldpc_decode_word_at(rate, llr, NULL, AR8030_LDPC_MAX_ITERS - 1, dec_a, NULL);
        found = at12 > 0 && memcmp(dec_a, dec_max, sizeof dec_max) != 0;
    }
    assert(found);

    int flips = 0;
    assert_decode_fail(rate, llr, NULL, 1, dec_a, &flips);
    int flips2 = -1;
    assert_decode_fail(rate, llr, NULL, 1, dec_b, &flips2);
    assert(!memcmp(dec_a, dec_b, sizeof dec_a) && flips == flips2);

    /* API contract: non-positive max_iters means "use AR8030_LDPC_MAX_ITERS". */
    int flips_max = -1, flips_zero = -1, flips_neg = -1;
    const int ret_max = ar8030_ldpc_decode_word_at(rate, llr, NULL, AR8030_LDPC_MAX_ITERS, dec_max, &flips_max);
    const int ret_zero = ar8030_ldpc_decode_word_at(rate, llr, NULL, 0, dec_zero, &flips_zero);
    const int ret_neg = ar8030_ldpc_decode_word_at(rate, llr, NULL, -7, dec_neg, &flips_neg);
    assert(ret_zero == ret_max && ret_neg == ret_max);
    assert(!memcmp(dec_zero, dec_max, sizeof dec_max));
    assert(!memcmp(dec_neg, dec_max, sizeof dec_max));
    assert(flips_zero == flips_max && flips_neg == flips_max);
    assert(flips_max == hard_flips(llr, dec_max));
    assert(ret_max == ar8030_ldpc_syndrome_at(rate, dec_max, NULL, NULL));
}

static void test_decode_llr_clamp_and_hard(void) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(AR8030_LDPC_R12);
    uint8_t word[L], dec[L];
    int16_t llr[L];

    memset(word, 0, sizeof word);
    fill_info(word, AR8030_LDPC_K, 1u);
    ar8030_ldpc_ref_encode(code, word);
    llr_from_bits(word, llr, 8000);
    corrupt_llr(llr, word, 50, 0x1212u);
    uint8_t was_corrupted[L] = { 0 };
    for (int e = 0; e < 50; e++) {
        const int at = (int)((0x1212u + (unsigned)e * 71u) % (unsigned)L);
        was_corrupted[at] = 1u;
    }
    int clamped = 0;
    for (int i = 0; i < L && clamped < 64; i++) {
        if (was_corrupted[i]) continue;
        llr[i] = llr[i] < 0 ? INT16_MIN : INT16_MAX;
        clamped++;
    }
    assert(clamped == 64);
    int flips = -1;
    assert(ar8030_ldpc_decode_word(llr, NULL, AR8030_LDPC_MAX_ITERS, dec, &flips) == 0);
    assert(!memcmp(dec, word, sizeof word));
    assert(flips > 0);

    memset(word, 0, sizeof word);
    word[11] = 1u;
    ar8030_ldpc_ref_encode(code, word);
    assert(word[10] == 0u && word[11] == 1u);
    llr_from_bits(word, llr, 20);
    llr[10] = 0;
    llr[11] = -1;
    flips = -1;
    assert(ar8030_ldpc_decode_word(llr, NULL, 0, dec, &flips) == 0);
    assert(flips == 0);
    assert(dec[10] == 0 && dec[11] == 1);
    assert(!memcmp(dec, word, sizeof word));
}

static void test_decode_null_flips(void) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(AR8030_LDPC_R12);
    uint8_t word[L], dec[L];
    int16_t llr[L];
    memset(word, 0, sizeof word);
    fill_info(word, AR8030_LDPC_K, 3u);
    ar8030_ldpc_ref_encode(code, word);
    llr_from_bits(word, llr, 30);
    corrupt_llr(llr, word, 20, 1u);
    assert(ar8030_ldpc_decode_word_at(AR8030_LDPC_R12, llr, NULL, 8, dec, NULL) == 0);
}

static void test_malformed_bit_inputs(void) {
    uint8_t info[AR8030_LDPC_K], cw[L], cw2[L], ref[L];
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(AR8030_LDPC_R12);
    memset(info, 0xff, sizeof info);
    memset(ref, 0, sizeof ref);
    for (int i = 0; i < AR8030_LDPC_K; i++) ref[i] = info[i] & 1u;
    ar8030_ldpc_ref_encode(code, ref);
    ar8030_ldpc_encode_word(info, cw);
    assert(!memcmp(cw, ref, sizeof cw));

    memcpy(cw2, cw, sizeof cw2);
    cw2[0] = 2u;
    cw2[1] = 3u;
    uint8_t masked[L];
    memcpy(masked, cw2, sizeof masked);
    masked[0] &= 1u;
    masked[1] &= 1u;
    assert(ar8030_ldpc_syndrome(cw2, NULL, NULL) == ar8030_ldpc_syndrome(masked, NULL, NULL));
}

int main(void) {
    test_checks_and_impl_turns();
    test_ref_syndrome_matches_impl(AR8030_LDPC_R12);
    test_ref_syndrome_matches_impl(AR8030_LDPC_R34);
    test_ref_syndrome_matches_impl(AR8030_LDPC_R23);
    test_rotate_boundary_syndrome();
    test_encode_word_vs_ref();
    test_ref_encode_all_rates();
    test_encode_short();
    test_encode_short_malformed();
    test_decode_clean_early_exit(AR8030_LDPC_R12);
    test_decode_clean_early_exit(AR8030_LDPC_R34);
    test_decode_clean_early_exit(AR8030_LDPC_R23);
    test_decode_correct_errors(AR8030_LDPC_R12);
    test_decode_correct_errors(AR8030_LDPC_R34);
    test_decode_correct_errors(AR8030_LDPC_R23);
    test_decode_iteration_limits(AR8030_LDPC_R12);
    test_decode_iteration_limits(AR8030_LDPC_R34);
    test_decode_iteration_limits(AR8030_LDPC_R23);
    test_decode_llr_clamp_and_hard();
    test_decode_null_flips();
    test_malformed_bit_inputs();
    puts("ar8030_ldpc_host_test: ok");
    return 0;
}
