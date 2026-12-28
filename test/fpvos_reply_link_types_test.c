/*
 * fpvos_reply_link_types_test.c — every host reply kind through fpvos_link_next + fpvos_reply_bits.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_link.h"
#include "fpvos_reply.h"

static const uint8_t k_ground[4] = { 4, 3, 2, 1 }, k_air[4] = { 0xaa, 0xbb, 0xcc, 0xdd };

static int bits_ok(uint8_t seq, const uint8_t ctl[7], const uint8_t *packet, size_t len) {
    uint8_t bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    return fpvos_reply_bits(seq, ctl, packet, len, bits) == 0;
}

static void expect_ctl_none(const uint8_t ctl[7]) {
    assert(ctl[6] == 0x08u && ctl[1] == 0u);
}

static void expect_ctl_rate(const uint8_t ctl[7], int mcs, int ask) {
    assert(ctl[1] == (ask ? 0xf3u : 0xf0u) && ctl[4] == (uint8_t)(0xc0 | (mcs + 2)));
}

static void run_repeats(fpvos_link *l, uint32_t left) {
    while (left--) {
        uint8_t seq = l->seq, packet[FPVOS_REPLY_PACKET_MAX], ctl[7];
        const size_t len = fpvos_link_next(l, &seq, packet, ctl);
        assert(len > 0u && bits_ok(seq, ctl, packet, len));
    }
}

static void test_login_and_reports(void) {
    fpvos_link l;
    uint8_t packet[FPVOS_REPLY_PACKET_MAX], ctl[7], seq = 0u;
    fpvos_link_init(&l, k_ground, 11u, 0, 0u);
    memcpy(l.air, k_air, 4u);
    l.have_air = 1;
    l.login = 1;
    const size_t n = fpvos_link_next(&l, &seq, packet, ctl);
    assert(n == 24u && bits_ok(seq, ctl, packet, n));
    assert(packet[12] == (1u | 8u << 2));
    expect_ctl_none(ctl);
    l.login = 0;
    l.seq = 1u;
    seq = 1u;
    const size_t n2 = fpvos_link_next(&l, &seq, packet, ctl);
    assert(n2 > 0u && bits_ok(seq, ctl, packet, n2));
}

static void test_commands_and_resend(void) {
    fpvos_link l;
    fpvos_link_init(&l, k_ground, 15u, 0, 0u);
    memcpy(l.air, k_air, 4u);
    l.have_air = 1;
    l.login = 0;

    fpvos_link_ask_video(&l);
    assert(fpvos_link_commands(&l));
    assert(l.start_left == FPVOS_LINK_REPEAT && l.key_left == FPVOS_LINK_REPEAT);
    run_repeats(&l, FPVOS_LINK_REPEAT);
    assert(l.start_left == 0u && l.key_left == FPVOS_LINK_REPEAT);
    assert(fpvos_link_commands(&l));
    run_repeats(&l, FPVOS_LINK_REPEAT);
    assert(!fpvos_link_commands(&l));

    fpvos_link_ask_width(&l, 4u);
    run_repeats(&l, FPVOS_LINK_REPEAT);

    fpvos_link_ask_mode(&l, 1920u, 1080u, 60u);
    run_repeats(&l, FPVOS_LINK_REPEAT);

    fpvos_link_ask_keyframe(&l);
    run_repeats(&l, FPVOS_LINK_REPEAT);

    fpvos_link_ask_power(&l, 400u);
    run_repeats(&l, FPVOS_LINK_REPEAT);

    fpvos_link_ask_low(&l, 1);
    run_repeats(&l, FPVOS_LINK_REPEAT);

    fpvos_link_ask_set(&l, 0x22u, (const uint8_t[]){ 0x64, 0 }, 2u);
    run_repeats(&l, FPVOS_LINK_REPEAT);
}

static void test_rate_and_power_ctl(void) {
    fpvos_link l;
    fpvos_link_init(&l, k_ground, 15u, 0, 0u);
    memcpy(l.air, k_air, 4u);
    l.have_air = 1;
    l.login = 0;
    fpvos_link_ask_rate(&l, 6, 3u);

    uint8_t seq = 10u, packet[FPVOS_REPLY_PACKET_MAX], ctl[7];
    l.seq = seq;
    int asked = 0, named = 0, none = 0;
    for (int i = 0; i < 10; i++) {
        const size_t len = fpvos_link_next(&l, &seq, packet, ctl);
        assert(len > 0u && bits_ok(seq, ctl, packet, len));
        if (ctl[1] == 0xf3u) {
            expect_ctl_rate(ctl, 6, 1);
            asked++;
        } else if (ctl[1] == 0xf0u) {
            expect_ctl_rate(ctl, 6, 0);
            named++;
        } else {
            none++;
        }
    }
    assert(asked == 3 && named == 4 && none == 3);

    l.dbm = 17;
    l.seq = 30u;
    seq = 30u;
    const size_t len = fpvos_link_next(&l, &seq, packet, ctl);
    assert(len > 0u && bits_ok(seq, ctl, packet, len));
    uint8_t ref[7];
    fpvos_reply_ctl_power(ref, 16);
    assert(!memcmp(ctl, ref, sizeof ctl));
}

static void test_no_air(void) {
    fpvos_link l;
    fpvos_link_init(&l, k_ground, 15u, 0, 0u);
    uint8_t seq = 0u, packet[FPVOS_REPLY_PACKET_MAX], ctl[7];
    assert(fpvos_link_next(&l, &seq, packet, ctl) == 0u);
}

int main(void) {
    test_no_air();
    test_login_and_reports();
    test_commands_and_resend();
    test_rate_and_power_ctl();
    puts("fpvos_reply_link_types_test: ok");
    return 0;
}