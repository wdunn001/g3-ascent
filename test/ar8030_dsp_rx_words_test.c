/*
 * words_table / ldpc_map validation, and words_bits of an all-zero block (the bit order is not checked).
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

int main(void) {
    test_ldpc_map_mcs();
    test_words_table_interleaver_ok();
    test_words_bits_zero_packed();
    return ar8030_harness_exit();
}