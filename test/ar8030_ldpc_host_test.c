/*
 * ar8030_ldpc_host_test.c — exhaustive host tests for service/ar8030_ldpc.c
 * (encode/decode, syndrome, short encoder, interleaver-facing helpers exercised
 * only where they live in this translation unit).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_ldpc_ref.h"
#include "ar8030_phy.h"
#include "ar8030_rx_wide.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

enum { L = AR8030_LDPC_N, Z = AR8030_LDPC_Z };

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

static void test_checks_and_turns(void) {
    static const struct { ar8030_ldpc_rate rate; int checks; } expect[] = {
        { AR8030_LDPC_R12, 1152 }, { AR8030_LDPC_R34, 576 }, { AR8030_LDPC_R23, 768 },
    };
    for (size_t i = 0; i < sizeof expect / sizeof expect[0]; i++) {
        assert(ar8030_ldpc_checks(expect[i].rate) == expect[i].checks);
        const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(expect[i].rate);
        int ref_turn[AR8030_LDPC_COLS], impl_turn[AR8030_LDPC_COLS];
        memset(ref_turn, 0x5a, sizeof ref_turn);
        memset(impl_turn, 0xa5, sizeof impl_turn);
        ar8030_ldpc_ref_turns(code, ref_turn);
        ar8030_ldpc_turns(expect[i].rate, impl_turn);
        assert(!memcmp(ref_turn, impl_turn, sizeof ref_turn));
    }
}

static void test_ref_syndrome_matches_impl(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    uint8_t word[L], sum_ref[AR8030_LDPC_CHECKS], sum_impl[AR8030_LDPC_CHECKS];
    uint8_t target[AR8030_LDPC_CHECKS];

    for (int trial = 0; trial < 32; trial++) {
        for (int i = 0; i < L; i++) word[i] = (uint8_t)(lcg() >> 31);
        for (int i = 0; i < AR8030_LDPC_CHECKS; i++) target[i] = (uint8_t)(lcg() >> 30);

        const int fails_ref =
            ar8030_ldpc_ref_syndrome_fails(code, word, target, sum_ref);
        const int fails_impl =
            ar8030_ldpc_syndrome_at(rate, word, target, sum_impl);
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
    /* A single 1 at each column edge exercises z-fold shifts in the syndrome path. */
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

    for (int trial = 0; trial < 24; trial++) {
        for (int i = 0; i < AR8030_LDPC_K; i++) info[i] = (uint8_t)((trial + i * 13) & 3u); /* includes 2,3 -> masked */
        ar8030_ldpc_encode_word(info, impl);
        ar8030_ldpc_ref_encode_r12(info, ref);
        assert(!memcmp(impl, ref, sizeof impl));
        assert(ar8030_ldpc_syndrome(impl, NULL, NULL) == 0);
        assert(ar8030_ldpc_ref_syndrome_fails(ar8030_ldpc_ref_code(AR8030_LDPC_R12), impl, NULL, NULL) == 0);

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

static void test_encode_short(void) {
    uint8_t info[AR8030_LDPC_K], word[L], parity_impl[AR8030_LDPC_K], parity_ref[AR8030_LDPC_K];

    static const struct { int n; int z; } shapes[] = {
        { 300, 96 }, { 72, 24 }, { 96, 24 }, { 48, 12 }, { 1, 24 }, { AR8030_LDPC_K, 96 },
    };

    for (size_t s = 0; s < sizeof shapes / sizeof shapes[0]; s++) {
        const int n = shapes[s].n, z = shapes[s].z;
        memset(info, 0, sizeof info);
        for (int i = 0; i < n; i++) info[i] = (uint8_t)((i * i / 7) & 1);

        ar8030_ldpc_ref_encode_short(info, n, z, parity_ref);
        ar8030_ldpc_encode_short(info, n, z, parity_impl);
        assert(!memcmp(parity_ref, parity_impl, (size_t)AR8030_LDPC_ROWS * z));

        if (n == 300 && z == Z) {
            ar8030_ldpc_encode_word(info, word);
            assert(!memcmp(parity_impl, word + AR8030_LDPC_K, (size_t)AR8030_LDPC_ROWS * z));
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

static void test_decode_clean_early_exit(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    const int checks = ar8030_ldpc_checks(rate);
    const int k = L - checks;
    uint8_t word[L], dec[L], target[AR8030_LDPC_CHECKS];
    int16_t llr[L];

    memset(word, 0, sizeof word);
    fill_info(word, k, 7u);
    ar8030_ldpc_ref_encode(code, word);
    llr_from_bits(word, llr, 40);
    (void)ar8030_ldpc_syndrome_at(rate, word, NULL, target);

    int flips = -1;
    assert(ar8030_ldpc_decode_word_at(rate, llr, NULL, 1, dec, &flips) == 0);
    assert(flips == 0);
    assert(!memcmp(dec, word, sizeof word));

    /* Scrambled on-air target */
    uint8_t mask[L];
    for (int i = 0; i < L; i++) mask[i] = (uint8_t)(((i * 29 + 5) >> 1) & 1);
    for (int i = 0; i < L; i++) word[i] ^= mask[i];
    llr_from_bits(word, llr, 36);
    (void)ar8030_ldpc_syndrome_at(rate, mask, NULL, target);
    assert(ar8030_ldpc_syndrome_at(rate, word, target, NULL) == 0);
    flips = -1;
    assert(ar8030_ldpc_decode_word_at(rate, llr, target, 3, dec, &flips) == 0);
    assert(flips == 0);
}

static void test_decode_correct_errors(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    const int checks = ar8030_ldpc_checks(rate);
    const int k = L - checks;
    uint8_t word[L], dec[L], target[AR8030_LDPC_CHECKS];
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
    }
}

static void test_decode_iteration_limits(ar8030_ldpc_rate rate) {
    const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rate);
    const int k = L - ar8030_ldpc_checks(rate);
    uint8_t word[L], dec[L];
    int16_t llr[L];

    memset(word, 0, sizeof word);
    fill_info(word, k, 0xdeadbeefu);
    ar8030_ldpc_ref_encode(code, word);
    llr_from_bits(word, llr, 32);
    corrupt_llr(llr, word, 200, 3u);

    assert(ar8030_ldpc_decode_word_at(rate, llr, NULL, 1, dec, NULL) > 0);

    /* max_iters <= 0 uses AR8030_LDPC_MAX_ITERS; negative must match 0 on the same LLRs. */
    uint8_t dec_def[L];
    const int fail_neg = ar8030_ldpc_decode_word_at(rate, llr, NULL, -4, dec, NULL);
    const int fail_def = ar8030_ldpc_decode_word_at(rate, llr, NULL, 0, dec_def, NULL);
    assert(fail_neg == fail_def);
    if (fail_def == 0) {
        assert(!memcmp(dec, dec_def, sizeof dec));
    }

    /* max_iters 0 uses AR8030_LDPC_MAX_ITERS */
    const int mild = rate == AR8030_LDPC_R12 ? 45 : rate == AR8030_LDPC_R34 ? 35 : 40;
    llr_from_bits(word, llr, 50);
    corrupt_llr(llr, word, mild, 11u);
    assert(ar8030_ldpc_decode_word_at(rate, llr, NULL, 0, dec, NULL) == 0);
}

static void test_decode_llr_clamp_and_hard(void) {
    uint8_t info[AR8030_LDPC_K], cw[L], dec[L];
    int16_t llr[L];

    memset(info, 0, sizeof info);
    ar8030_ldpc_encode_word(info, cw);
    for (int i = 0; i < L; i++) {
        /* Stay within int16_t representation; decoder must clamp to +/-8000. */
        llr[i] = cw[i] ? INT16_MIN : INT16_MAX;
    }
    assert(ar8030_ldpc_decode_word(llr, NULL, 4, dec, NULL) == 0);
    assert(!memcmp(dec, cw, sizeof cw));

    /* Hard decision uses sign of llr_in before clamp (+0 -> 0, -1 -> 1). Pick info so
     * those hard bits match a valid codeword and the decoder early-exits without flips. */
    memset(info, 0, sizeof info);
    info[11] = 1u;
    ar8030_ldpc_encode_word(info, cw);
    assert(cw[10] == 0u && cw[11] == 1u);
    llr_from_bits(cw, llr, 20);
    llr[10] = 0;
    llr[11] = -1;
    int flips = -1;
    assert(ar8030_ldpc_decode_word(llr, NULL, 0, dec, &flips) == 0);
    assert(flips == 0);
    assert(dec[10] == 0 && dec[11] == 1);
    assert(!memcmp(dec, cw, sizeof cw));
}

static void test_decode_null_flips(void) {
    uint8_t info[AR8030_LDPC_K], cw[L], dec[L];
    int16_t llr[L];
    memset(info, 0, sizeof info);
    ar8030_ldpc_encode_word(info, cw);
    llr_from_bits(cw, llr, 30);
    corrupt_llr(llr, cw, 20, 1u);
    assert(ar8030_ldpc_decode_word_at(AR8030_LDPC_R12, llr, NULL, 8, dec, NULL) == 0);
}

static void test_malformed_bit_inputs(void) {
    uint8_t info[AR8030_LDPC_K], cw[L], cw2[L];
    memset(info, 0xff, sizeof info);
    ar8030_ldpc_encode_word(info, cw);
    ar8030_ldpc_ref_encode_r12(info, cw2);
    assert(!memcmp(cw, cw2, sizeof cw));

    /* Syndrome reduces sums mod 2 even if input bytes are not 0/1 */
    memcpy(cw2, cw, sizeof cw2);
    cw2[0] = 2u;
    cw2[1] = 3u;
    uint8_t masked[L];
    memcpy(masked, cw2, sizeof masked);
    masked[0] &= 1u;
    masked[1] &= 1u;
    assert(ar8030_ldpc_syndrome(cw2, NULL, NULL) == ar8030_ldpc_syndrome(masked, NULL, NULL));
}

static void test_interleaver_maps(void) {
    static const struct { int mcs, words; uint64_t sum; } k_map[] = {
        { -1, 1, 0x3cb64b7b0d46aa2dull }, { 0, 2, 0x17da08ce9f80e995ull }, { 3, 4, 0xb41f456ff8a23a5dull },
        { 5, 4, 0xb41f456ff8a23a5dull }, { 6, 8, 0x72227ce494503d35ull }, { 8, 8, 0x72227ce494503d35ull },
        { 10, 12, 0xf47d36ed678bc04dull },
    };
    static uint16_t at[AR8030_LDPC_MAX_WORDS * L];
    for (size_t m = 0; m < sizeof k_map / sizeof k_map[0]; m++) {
        static uint8_t seen[AR8030_LDPC_MAX_WORDS * L];
        const int n = k_map[m].words * L;
        uint64_t sum = 0xcbf29ce484222325ull;
        memset(seen, 0, sizeof seen);
        assert(ar8030_interleaver(k_map[m].mcs, at) == k_map[m].words);
        for (int i = 0; i < n; i++) {
            assert(at[i] < (uint16_t)n && !seen[at[i]]);
            seen[at[i]] = 1u;
            sum = (sum ^ (at[i] & 0xffu)) * 0x100000001b3ull;
            sum = (sum ^ (at[i] >> 8)) * 0x100000001b3ull;
        }
        assert(sum == k_map[m].sum);
    }
    assert(ar8030_interleaver(4, at) == 0);
}

static void wide_map_bijection(int mhz, int mcs, int words) {
    static uint32_t at[AR8030_WORDS_WIDE * L];
    static uint8_t seen[AR8030_WORDS_WIDE * L];
    const int n = words * L;
    assert(ar8030_interleaver_wide(mhz, mcs, at) == words);
    memset(seen, 0, (size_t)n);
    for (int i = 0; i < n; i++) {
        assert(at[i] < (uint32_t)n && !seen[at[i]]);
        seen[at[i]] = 1u;
    }
}

static void test_interleaver_wide_edges(void) {
    static uint32_t at[AR8030_WORDS_WIDE * L];
    assert(ar8030_interleaver_wide(15, 0, at) == 0);
    assert(ar8030_interleaver_wide(10, 4, at) == 0);
    /* Wide burst word counts follow ar8030_rates_wide / fpvos_burst pairing: MCS -1 is 2 words at 10 MHz, not the narrow 1. */
    wide_map_bijection(10, -1, 2);
    wide_map_bijection(20, 0, 8);
    assert(ar8030_interleaver_wide(40, 10, at) == 48);
}

static void test_scrambler_and_tone_signs(void) {
    static uint16_t tones[24 * 384];
    static uint8_t in_phase[24 * 384], quadrature[24 * 384], data[9216];
    for (int i = 0; i < 24 * 384; i++) tones[i] = (uint16_t)(i % 384 + 24);
    ar8030_tone_signs(tones, 384, in_phase, quadrature);
    static const int k_at[8] = { 0, 1, 190, 191, 192, 193, 384 + 192, 23 * 384 + 383 };
    static const uint8_t k_in[8] = { 0, 1, 0, 1, 1, 1, 0, 0 }, k_quad[8] = { 1, 0, 1, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 8; i++) assert(in_phase[k_at[i]] == k_in[i] && quadrature[k_at[i]] == k_quad[i]);

    ar8030_data_scrambler(data, sizeof data);
    unsigned ones = 0u, last = 0u;
    for (size_t i = 0; i < sizeof data; i++) ones += data[i];
    for (size_t i = sizeof data - 16u; i < sizeof data; i++) last = last << 1 | data[i];
    assert(ones == 4621u && last == 0xe298u);
}

static void test_matrix_degree_bounds(void) {
    const ar8030_ldpc_rate rates[] = { AR8030_LDPC_R12, AR8030_LDPC_R34, AR8030_LDPC_R23 };
    for (size_t r = 0; r < sizeof rates / sizeof rates[0]; r++) {
        const ar8030_ldpc_ref_mat *code = ar8030_ldpc_ref_code(rates[r]);
        for (int row = 0; row < code->rows; row++) {
            int deg = 0;
            for (int c = 0; c < AR8030_LDPC_COLS; c++) {
                if (code->base[row][c] >= 0) deg++;
            }
            assert(deg > 0 && deg <= AR8030_LDPC_MAX_DEGREE);
        }
    }
}

int main(void) {
    test_checks_and_turns();
    test_matrix_degree_bounds();
    test_ref_syndrome_matches_impl(AR8030_LDPC_R12);
    test_ref_syndrome_matches_impl(AR8030_LDPC_R34);
    test_ref_syndrome_matches_impl(AR8030_LDPC_R23);
    test_rotate_boundary_syndrome();
    test_encode_word_vs_ref();
    test_ref_encode_all_rates();
    test_encode_short();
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
    test_interleaver_maps();
    test_interleaver_wide_edges();
    test_scrambler_and_tone_signs();
    puts("ar8030_ldpc_host_test: ok");
    return 0;
}