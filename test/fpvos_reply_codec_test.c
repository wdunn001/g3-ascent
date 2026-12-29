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

/* architecture.md: X1[(1627 - id + c) % 2047] ^ X2[(1627 + c) % 2047]; use 64-bit so `at` does not wrap early. */
static void gold_ref(uint8_t identity, uint32_t at, uint8_t *bits, size_t n) {
    static const int k_own[] = { 3, 6, 9, 11 }, k_common[] = { 9, 11 };
    uint8_t own[SIGN_LEN], common[SIGN_LEN];
    lfsr11_ref(own, k_own, 4);
    lfsr11_ref(common, k_common, 2);
    for (size_t i = 0; i < n; i++) {
        const uint64_t p = (uint64_t)GOLD_AT + (uint64_t)at + (uint64_t)i;
        bits[i] = own[(unsigned)((p - identity) % SIGN_LEN)] ^ common[(unsigned)(p % SIGN_LEN)];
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
    assert(fpvos_reply_identity((const uint8_t[]){ 0x01, 0x02, 0x04, 0x08 }) == (uint8_t)(0x01u ^ 0x02u ^ 0x04u ^ 0x08u));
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
    /* Large `at`: uint32 wrap used to disagree with the documented modulus; 64-bit index is canonical. */
    fpvos_reply_gold(200u, 0xffffff00u, a, 64u);
    gold_ref(200u, 0xffffff00u, b, 64u);
    assert(!memcmp(a, b, 64u));
    fpvos_reply_gold(3u, 0xfffff000u, a, 128u);
    gold_ref(3u, 0xfffff000u, b, 128u);
    assert(!memcmp(a, b, 128u));
}

/* The check byte's rule has no source but the code (open8030_phy_ctrl_check()): this pins the bytes it is made of and the rule as it
 * is now; it does not show the rule to be right. A step is put another way here, so that a change in the code's table shows: times
 * x^2 modulo x^6 + x^5 + x + 1, and nothing for 248 and more. */
static uint8_t check_step(uint8_t v) {
    unsigned x = (unsigned)v << 2;
    if (v >= 248u) return 0u;
    for (int bit = 9; bit >= 6; bit--) if (x >> bit & 1u) x ^= 0x63u << (bit - 6);
    return (uint8_t)x;
}

static uint8_t expect_phy_check(const uint8_t body[7]) {
    uint8_t acc = 0u;
    for (int i = 1; i <= 5; i++) acc = check_step((uint8_t)(acc ^ body[i]));
    return check_step((uint8_t)(acc ^ body[6] ^ 0xf0u)); /* (its upper half is not sent, and counts as ones) */
}

static void test_ctl(void) {
    uint8_t msg[7], body[7];

    fpvos_reply_ctl_none(msg);
    memset(body, 0, 7u);
    body[6] = 0x08u;
    assert(!memcmp(msg + 1, body + 1, 6u) && msg[0] == expect_phy_check(body));

    /* docs/architecture.md, "Rate request": MCS 6 is `f3 05 00 c8`, and once it is given the command goes to 0 */
    fpvos_reply_ctl_rate(msg, 6, 1);
    assert(!memcmp(msg + 1, (const uint8_t[]){ 0xf3, 0x05, 0x00, 0xc8, 0, 0 }, 6u));
    fpvos_reply_ctl_rate(msg, 6, 0);
    assert(!memcmp(msg + 1, (const uint8_t[]){ 0xf0, 0x05, 0x00, 0xc8, 0, 0 }, 6u));
    /* "The air unit's power": `6 | dBm << 4 | direction << 12`, down is 2. 21 dBm: 0x2156 */
    fpvos_reply_ctl_power(msg, 21);
    assert(!memcmp(msg + 1, (const uint8_t[]){ 0x18, 0x08, 0x56, 0x21, 0, 0 }, 6u));

    for (int ask = 0; ask < 2; ask++) {
        for (int mcs = -1; mcs <= 10; mcs++) {
            fpvos_reply_ctl_rate(msg, mcs, ask);
            memset(body, 0, 7u);
            body[1] = ask ? 0xf3u : 0xf0u;
            body[2] = 0x05u;
            body[4] = (uint8_t)(0xc0 | (mcs + 2));
            assert(msg[0] == expect_phy_check(body));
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

static uint32_t pack_symbol_bit(const uint8_t bits[FPVOS_REPLY_TONES], int k) {
    const int half = (int)FPVOS_REPLY_TONES / 2;
    return (uint32_t)(bits[k < half ? half - 1 - k : 3 * half - 1 - k] & 1u);
}

static void test_wave_and_dsp(void) {
    static ar8030_ci16 w[FPVOS_REPLY_OUT_SAMPLES];
    uint8_t bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    uint8_t ctl[7], packet[16];
    const double carrier = -493312.5;
    memset(packet, 0xa5, sizeof packet);
    fpvos_reply_ctl_none(ctl);
    assert(fpvos_reply_bits(3u, ctl, packet, sizeof packet, bits) == 0);

    assert(fpvos_reply_wave(1u, NULL, carrier, 1.0f, w, FPVOS_REPLY_OUT_SAMPLES) == 0u);
    assert(fpvos_reply_wave(1u, bits, carrier, 1.0f, NULL, FPVOS_REPLY_OUT_SAMPLES) == 0u);
    assert(fpvos_reply_wave(1u, bits, carrier, 1.0f, w, FPVOS_REPLY_OUT_SAMPLES - 1u) == 0u);
    assert(fpvos_reply_wave(1u, bits, carrier, 500.0f, w, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);

    static ar8030_ci16 w2[FPVOS_REPLY_OUT_SAMPLES];
    assert(fpvos_reply_wave(1u, bits, carrier, 500.0f, w2, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);
    assert(!memcmp(w, w2, sizeof w));

    double e = 0.0;
    for (int i = 100; i < 9100; i++) e += (double)w[i].i * w[i].i + (double)w[i].q * w[i].q;
    assert(fabs(sqrt(e / 9000.0) - 500.0) < 15.0);
    for (int i = 0; i < 28; i++) assert(w[i].i == 0 && w[i].q == 0);
    for (int i = 28 + 9152; i < (int)FPVOS_REPLY_OUT_SAMPLES; i++) assert(w[i].i == 0 && w[i].q == 0);

    for (size_t i = 0u; i < FPVOS_REPLY_OUT_SAMPLES; i++)
        assert(w[i].i <= 2047 && w[i].i >= -2047 && w[i].q <= 2047 && w[i].q >= -2047);

    uint8_t bits_id[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    assert(fpvos_reply_bits(3u, ctl, packet, sizeof packet, bits_id) == 0);
    assert(fpvos_reply_wave(9u, bits_id, carrier, 500.0f, w2, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);
    assert(memcmp(w, w2, sizeof w) != 0);

    static uint32_t turns[FPVOS_SLOT_SYM_SAMPLES], msg[FPVOS_SLOT_MSG_WORDS * FPVOS_SLOT_SYMBOLS];
    fpvos_reply_turns(carrier, turns);
    fpvos_reply_message(bits, carrier, 500.0f, msg);
    assert((turns[0] & 0xffffu) == 0x7fffu && (turns[0] >> 16) == 0u);
    for (int s = 0; s < (int)FPVOS_REPLY_SYMBOLS; s++) {
        const uint8_t *sym = bits + s * (int)FPVOS_REPLY_TONES;
        const uint32_t *m = msg + (size_t)s * FPVOS_SLOT_MSG_WORDS;
        for (int k = 0; k < (int)FPVOS_REPLY_TONES; k++) {
            const uint32_t bit = pack_symbol_bit(sym, k);
            const uint32_t got = (m[2 + (unsigned)k / 27] >> (31 - k % 27)) & 1u;
            assert(got == bit);
        }
    }
    _Static_assert(FPVOS_SLOT_SAMPLES == FPVOS_REPLY_OUT_SAMPLES, "layout");
    _Static_assert(FPVOS_SLOT_SYMBOLS == FPVOS_REPLY_SYMBOLS, "layout");

    const int sym = 2, tone = 40;
    assert(!is_pilot(sym, tone));
    const size_t bit_at = (size_t)sym * FPVOS_REPLY_TONES + (size_t)tone;
    bits[bit_at] ^= 1u;
    assert(fpvos_reply_wave(1u, bits, carrier, 500.0f, w2, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);
    assert(memcmp(w, w2, sizeof w) != 0);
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
