/*
 * fpvos_reply_codec_test.c — fpvos_reply.c: identity, Gold, control bytes, bits, wave, DSP helpers.
 *
 * Expectations come from include/fpvos_reply.h, open8030_mac.h, and the LFSR definition in the module comment.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_reply.h"
#include "open8030_mac.h"

#define SIGN_LEN 2047u
#define GOLD_AT  1627u

static void lfsr11_ref(uint8_t x[SIGN_LEN], const int *taps, int n) {
    memset(x, 0, SIGN_LEN);
    x[0] = 1u;
    for (int i = 11; i < (int)SIGN_LEN; i++)
        for (int k = 0; k < n; k++) x[i] ^= x[i - taps[k]];
}

static void gold_ref(uint8_t identity, uint32_t at, uint8_t *bits, size_t n) {
    static const int k_own[] = { 3, 6, 9, 11 }, k_common[] = { 9, 11 };
    uint8_t own[SIGN_LEN], common[SIGN_LEN];
    lfsr11_ref(own, k_own, 4);
    lfsr11_ref(common, k_common, 2);
    for (size_t i = 0; i < n; i++) {
        const uint32_t p = GOLD_AT + at + (uint32_t)i;
        bits[i] = own[(p - identity) % SIGN_LEN] ^ common[p % SIGN_LEN];
    }
}

static int carrier_of(int tone) {
    return tone + (tone >= (int)FPVOS_REPLY_TONES / 2);
}

static int is_pilot(int symbol, int tone) {
    return carrier_of(tone) % 9 == 8 - 3 * (symbol % 3);
}

/* Downlink tone-sign LFSR at (carrier + SIGN_AT - symbol) % 2047; pilots carry unsigned 0 (architecture.md). */
static void tone_sign_seq(uint8_t x[2047]) {
    static const uint8_t q[11] = { 0, 0, 0, 1, 0, 1, 1, 1, 0, 0, 0 };
    memcpy(x, q, sizeof q);
    for (int i = 11; i < 2047; i++) x[i] = (uint8_t)(x[i - 11] ^ x[i - 2]);
}

static uint8_t unsigned_tone_bit(const uint8_t bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES],
                                 const uint8_t sign[2047], int symbol, int tone) {
    const int c = carrier_of(tone);
    return (uint8_t)(bits[symbol * (int)FPVOS_REPLY_TONES + tone] ^
                     sign[(c + 218 - symbol) % 2047]);
}

static void test_identity(void) {
    static const uint8_t z[4];
    assert(fpvos_reply_identity(z) == 0u);
    for (unsigned i = 0u; i < 256u; i++) {
        uint8_t a[4] = { (uint8_t)i, 0, 0, 0 };
        assert(fpvos_reply_identity(a) == (uint8_t)i);
        a[1] = (uint8_t)i;
        assert(fpvos_reply_identity(a) == 0u);
    }
    assert(fpvos_reply_identity((const uint8_t[]){ 0x11, 0x22, 0x33, 0x0f }) == 0x0fu);
}

static void test_gold(void) {
    uint8_t a[512], b[512];
    for (uint8_t id = 0u; id < 16u; id++) {
        for (uint32_t at = 0u; at < 500u; at += 47u) {
            for (size_t n = 1u; n <= 400u; n += 99u) {
                fpvos_reply_gold(id, at, a, n);
                gold_ref(id, at, b, n);
                assert(!memcmp(a, b, n));
            }
        }
    }
    /* wrap: large `at` + n still matches reference modulus SIGN_LEN */
    fpvos_reply_gold(200u, 0xffffff00u, a, 64u);
    gold_ref(200u, 0xffffff00u, b, 64u);
    assert(!memcmp(a, b, 64u));
}

static uint8_t expect_phy_check(const uint8_t body[7]) {
    uint8_t acc = open8030_crc8_update(0u, body + 1, 5u);
    const uint8_t tail = (uint8_t)(body[6] | 0xf0u);
    return open8030_crc8_step((uint8_t)(acc ^ tail));
}

static void test_ctl(void) {
    uint8_t msg[7], body[7];

    fpvos_reply_ctl_none(msg);
    memset(body, 0, 7u);
    body[6] = 0x08u;
    assert(!memcmp(msg + 1, body + 1, 6u) && msg[0] == expect_phy_check(body));

    for (int ask = 0; ask < 2; ask++) {
        for (int mcs = -1; mcs <= 10; mcs++) {
            fpvos_reply_ctl_rate(msg, mcs, ask);
            memset(body, 0, 7u);
            body[1] = ask ? 0xf3u : 0xf0u;
            body[2] = 0x05u;
            body[4] = (uint8_t)(0xc0 | (mcs + 2));
            assert(msg[0] == expect_phy_check(body) && msg[0] == open8030_phy_ctrl_check(body));
            assert(msg[1] == body[1] && msg[4] == body[4]);
        }
    }

    for (int dbm = 0; dbm < 64; dbm++) {
        const uint32_t word = 6u | (uint32_t)dbm << 4 | 2u << 12;
        fpvos_reply_ctl_power(msg, dbm);
        memset(body, 0, 7u);
        body[1] = 0x18u;
        body[2] = 0x08u;
        body[3] = (uint8_t)word;
        body[4] = (uint8_t)(word >> 8);
        assert(msg[0] == expect_phy_check(body));
        assert(msg[3] == (uint8_t)(6u | ((unsigned)dbm << 4)));
        assert(msg[4] == (uint8_t)((6u | ((unsigned)dbm << 4) | 2u << 12) >> 8));
    }
}

static void test_bits_errors_and_bounds(void) {
    uint8_t bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    uint8_t ctl[7], packet[FPVOS_REPLY_PACKET_MAX];
    memset(packet, 0x5au, sizeof packet);
    fpvos_reply_ctl_none(ctl);

    assert(fpvos_reply_bits(0u, NULL, packet, 1u, bits) == -1);
    assert(fpvos_reply_bits(0u, ctl, NULL, 1u, bits) == -1);
    assert(fpvos_reply_bits(0u, ctl, packet, FPVOS_REPLY_PACKET_MAX + 1u, bits) == -1);
    assert(fpvos_reply_bits(0u, ctl, packet, FPVOS_REPLY_PACKET_MAX, bits) == 0);
    assert(fpvos_reply_bits(0u, ctl, packet, 0u, bits) == 0);

    uint8_t b0[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    uint8_t b1[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    assert(fpvos_reply_bits(7u, ctl, packet, 4u, b0) == 0);
    assert(fpvos_reply_bits(7u, ctl, packet, 4u, b1) == 0);
    assert(!memcmp(b0, b1, sizeof b0));
    assert(fpvos_reply_bits(8u, ctl, packet, 4u, b1) == 0);
    assert(memcmp(b0, b1, sizeof b0) != 0);

    uint8_t sign[2047];
    tone_sign_seq(sign);
    for (int s = 0; s < (int)FPVOS_REPLY_SYMBOLS; s++)
        for (int t = 0; t < (int)FPVOS_REPLY_TONES; t++)
            if (is_pilot(s, t))
                assert(!unsigned_tone_bit(b0, sign, s, t));
}

static void test_wave_and_dsp(void) {
    static ar8030_ci16 w[FPVOS_REPLY_OUT_SAMPLES];
    uint8_t bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    uint8_t ctl[7], packet[16];
    memset(packet, 0xa5, sizeof packet);
    fpvos_reply_ctl_none(ctl);
    assert(fpvos_reply_bits(3u, ctl, packet, sizeof packet, bits) == 0);

    assert(fpvos_reply_wave(1u, NULL, -493312.5, 1.0f, w, FPVOS_REPLY_OUT_SAMPLES) == 0u);
    assert(fpvos_reply_wave(1u, bits, -493312.5, 1.0f, NULL, FPVOS_REPLY_OUT_SAMPLES) == 0u);
    assert(fpvos_reply_wave(1u, bits, -493312.5, 1.0f, w, FPVOS_REPLY_OUT_SAMPLES - 1u) == 0u);
    assert(fpvos_reply_wave(1u, bits, -493312.5, 1.0f, w, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);

    static ar8030_ci16 w2[FPVOS_REPLY_OUT_SAMPLES];
    assert(fpvos_reply_wave(1u, bits, -493312.5, 1.0f, w2, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);
    assert(!memcmp(w, w2, sizeof w));

    for (int i = 0; i < 28; i++) assert(w[i].i == 0 && w[i].q == 0);

    static uint32_t turns[FPVOS_SLOT_SYM_SAMPLES], msg[FPVOS_SLOT_MSG_WORDS * FPVOS_SLOT_SYMBOLS];
    fpvos_reply_turns(-493312.5, turns);
    fpvos_reply_message(bits, -493312.5, 500.0f, msg);
    assert((turns[0] & 0xffffu) == 0x7fffu && (turns[0] >> 16) == 0u);
    assert(msg[0] != 0u || msg[FPVOS_SLOT_MSG_WORDS] != 0u);
    _Static_assert(FPVOS_SLOT_SAMPLES == FPVOS_REPLY_OUT_SAMPLES, "layout");
    _Static_assert(FPVOS_SLOT_SYMBOLS == FPVOS_REPLY_SYMBOLS, "layout");
}

int main(void) {
    test_identity();
    test_gold();
    test_ctl();
    test_bits_errors_and_bounds();
    test_wave_and_dsp();
    puts("fpvos_reply_codec_test: ok");
    return 0;
}