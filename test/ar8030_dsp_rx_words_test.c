/*
 * words_table / ldpc_map validation, and where words_bits finds each bit of what the DSP packs.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <string.h>

static void test_ldpc_map_mcs(void) {
    ar8030_ldpc_map m;
    EXPECT_EQ(ar8030_ldpc_map_make(&m, 3), 0);
    EXPECT(m.words > 0);
    EXPECT(m.map != NULL);
    ar8030_ldpc_map_free(&m);
    memset(&m, 0, sizeof m);
    EXPECT_EQ(ar8030_ldpc_map_make(&m, 99), -1);
}

static void test_words_table_interleaver_ok(void) {
    uint16_t map[AR8030_LDPC_MAX_WORDS * AR8030_LDPC_N];
    const int words = ar8030_interleaver(3, map);
    EXPECT(words > 0);
    ar8030_words_tab w;
    EXPECT_EQ(ar8030_words_table(&w, map, words, AR8030_LDPC_R12, 2), 0);
    EXPECT_EQ(w.bits, 2);
    EXPECT(w.pairs > 0);
}

static void test_words_bits_zero_packed(void) {
    const int rate = AR8030_LDPC_R12;
    const int pairs = 2;
    const int bits = AR8030_LDPC_N - ar8030_ldpc_checks((ar8030_ldpc_rate)rate);
    const int to = (bits / 16 + 15) / 16;
    uint8_t packed[2 * to * 64];
    uint8_t back[2 * pairs * bits];
    memset(packed, 0, sizeof packed);
    ar8030_words_bits(packed, rate, pairs, back);
    for (int i = 0; i < 2 * pairs * bits; i++)
        EXPECT_EQ(back[i], 0);
}

/* The DSP puts a pair's data bits, 16 of each word at a time, into rows of 32 lanes (even: the first word, odd: the later one) in turn,
 * and shifts what a row has down by one for the new ones at the top. A single bit set comes out at its own place and nowhere else. */
static void test_words_bits_each_place(void) {
    static uint16_t packed[AR8030_PAIRS_MAX * 7][32];
    static uint8_t back[2 * AR8030_PAIRS_MAX * AR8030_LDPC_N];
    static const int k_data[3] = { 1152, 1728, 1536 }, k_rows[3] = { 5, 7, 6 }; /* 16 bits deep: 72, 108, 96 lots */
    for (int rate = 0; rate < 3; rate++) {
        for (int pairs = 1; pairs <= AR8030_PAIRS_MAX; pairs += 5) {
            const int all = 2 * pairs * k_data[rate];
            for (int one = rate; one < all; one += 97) {
                const int word = one / k_data[rate], bit = one % k_data[rate];
                memset(packed, 0, sizeof packed);
                for (int lot = 0; lot < k_data[rate] / 16; lot++) {
                    uint16_t *row = packed[word % pairs * k_rows[rate] + lot % k_rows[rate]];
                    for (int lane = 0; lane < 32; lane++) row[lane] >>= 1;
                    if (lot == bit / 16) row[2 * (bit % 16) + word / pairs] |= 0x8000u;
                }
                memset(back, 7, sizeof back);
                ar8030_words_bits((const uint8_t *)packed, rate, pairs, back);
                int wrong = 0;
                for (int i = 0; i < all; i++) wrong += back[i] != (i == one);
                EXPECT_EQ(wrong, 0);
                EXPECT((size_t)all == sizeof back || back[all] == 7u);
            }
        }
    }
}

int main(void) {
    test_ldpc_map_mcs();
    test_words_bits_each_place();
    test_words_table_interleaver_ok();
    test_words_bits_zero_packed();
    return ar8030_harness_exit();
}
