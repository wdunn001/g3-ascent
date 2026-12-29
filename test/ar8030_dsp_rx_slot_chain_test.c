/*
 * Slot DDC and slot_seek on silent input, and symbol 0's table words (a pin of their encoding).
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <string.h>

static void test_slot_ddc_silent(void) {
    static ar8030_ci16 in[AR8030_SLOT_HIST + AR8030_SLOT_IN];
    static ar8030_ci16 out[AR8030_SLOT_OUT];
    static ar8030_slot_ddc d;
    memset(in, 0, sizeof in);
    ar8030_slot_ddc_init(&d);
    ar8030_slot_ddc_run(&d, in + AR8030_SLOT_HIST, out);
    for (int i = 0; i < AR8030_SLOT_OUT; i++) {
        EXPECT_EQ(out[i].i, 0);
        EXPECT_EQ(out[i].q, 0);
    }
}

static void test_sym0_words_encoding(void) {
    int8_t sign[AR8030_TONES_5M];
    uint32_t out[AR8030_TONES_5M];
    for (size_t t = 0; t < AR8030_TONES_5M; t++)
        sign[t] = (int8_t)((t % 3 == 0) ? 0 : (t & 1 ? 1 : -1));
    ar8030_sym0_words(sign, out);
    for (size_t t = 0; t < AR8030_TONES_5M; t++) {
        const uint32_t w = out[t] & 0xffffu;
        if (sign[t] > 0)
            EXPECT_EQ(w, 32767u);
        else if (sign[t] < 0)
            EXPECT_EQ(w, 32769u); /* int16 bits of -32767 */
        else
            EXPECT_EQ(w, 0u);
    }
}

static void test_slot_seek_silent(void) {
    static ar8030_ci16 time[FPVOS_BINS_HIST + AR8030_SLOT_OUT];
    uint32_t num[FPVOS_SEEK_WORDS];
    memset(time, 0, sizeof time);
    ar8030_slot_seek(time, num);
    EXPECT_EQ(num[FPVOS_SEEK_BEST], 0u);
    EXPECT_EQ(num[FPVOS_SEEK_ALL], 0u);
}

int main(void) {
    test_slot_ddc_silent();
    test_sym0_words_encoding();
    test_slot_seek_silent();
    return ar8030_harness_exit();
}