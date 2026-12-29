/*
 * fpvos_reply_link_types_test.c — every host reply kind through fpvos_link_next + fpvos_reply_bits.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_osd.h"
#include "fpvos_link.h"
#include "fpvos_reply.h"
#include "open8030_mac.h"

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

/* The code's own check byte: only the bytes under it are tested here. */
static uint8_t phy_check(const uint8_t body[7]) {
    return open8030_phy_ctrl_check(body);
}

/* architecture.md: command 8, sub-type 6; direction "down" = 2 in bit 12. */
static void expect_ctl_power_docs(const uint8_t ctl[7], int dbm_air) {
    const uint32_t word = 6u | (uint32_t)dbm_air << 4 | 2u << 12;
    const uint8_t body[7] = { 0u, 0x18u, 0x08u, (uint8_t)word, (uint8_t)(word >> 8), 0u, 0u };
    assert(ctl[0] == phy_check(body));
    assert(ctl[1] == 0x18u && ctl[2] == 0x08u && ctl[3] == body[3] && ctl[4] == body[4]);
}

static size_t next_cmd(fpvos_link *l, uint8_t *seq, uint8_t packet[FPVOS_REPLY_PACKET_MAX], uint8_t ctl[7],
                       open8030_mac_packet *p) {
    const size_t len = fpvos_link_next(l, seq, packet, ctl);
    assert(len > 0u && bits_ok(*seq, ctl, packet, len));
    assert(open8030_mac_parse(packet, len, p) == 0 && p->payload_count == 1u);
    return len;
}

static void assert_air_cmd(const open8030_mac_packet *p, uint8_t msg_no, uint8_t cmd, const uint8_t *tail,
                           size_t tail_len) {
    assert(p->payloads[0].port == OPEN8030_PORT_AIR_CMD);
    const uint8_t *d = p->payloads[0].data;
    assert(d[3] == msg_no && d[6] == cmd);
    if (tail_len) assert(!memcmp(d + 7, tail, tail_len));
}

static void assert_port0_width(const open8030_mac_packet *p, uint8_t width) {
    open8030_port0_cmd c;
    size_t used = 0u;
    assert(p->payloads[0].port == 0u);
    assert(open8030_port0_parse(p->payloads[0].data, p->payloads[0].length, &c, &used) == 0);
    assert(c.cmd == 9u && c.length == 1u && c.payload[0] == width);
}

static void run_air_repeats(fpvos_link *l, uint32_t left, uint8_t msg_no, uint8_t cmd, const uint8_t *tail,
                            size_t tail_len) {
    open8030_mac_packet p;
    while (left--) {
        uint8_t seq = l->seq, packet[FPVOS_REPLY_PACKET_MAX], ctl[7];
        (void)next_cmd(l, &seq, packet, ctl, &p);
        assert_air_cmd(&p, msg_no, cmd, tail, tail_len);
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
    fpvos_link_init(&l, k_ground, 15u, 0, 7u);
    memcpy(l.air, k_air, 4u);
    l.have_air = 1;
    l.login = 0;

    fpvos_link_ask_video(&l);
    assert(fpvos_link_commands(&l));
    assert(l.start_left == FPVOS_LINK_REPEAT && l.key_left == FPVOS_LINK_REPEAT);
    const uint8_t start_no = l.start_no, key_no = l.key_no;
    run_air_repeats(&l, FPVOS_LINK_REPEAT, start_no, AR8030_CMD_START_VID, (const uint8_t[]){ 1u }, 1u);
    assert(l.start_left == 0u && l.key_left == FPVOS_LINK_REPEAT);
    assert(fpvos_link_commands(&l));
    run_air_repeats(&l, FPVOS_LINK_REPEAT, key_no, AR8030_CMD_KEYFRAME, (const uint8_t[]){ 1u }, 1u);
    assert(!fpvos_link_commands(&l));

    fpvos_link_ask_width(&l, 4u);
    assert(l.width_left == FPVOS_LINK_REPEAT);
    open8030_mac_packet p;
    for (uint32_t n = 0u; n < FPVOS_LINK_REPEAT; n++) {
        uint8_t seq = l.seq, packet[FPVOS_REPLY_PACKET_MAX], ctl[7];
        (void)next_cmd(&l, &seq, packet, ctl, &p);
        assert_port0_width(&p, 4u);
    }
    assert(l.width_left == 0u);

    fpvos_link_ask_mode(&l, 1920u, 1080u, 60u);
    const uint8_t mode_no = l.mode_no;
    const uint8_t mode_tail[6] = { 0u, 0x80u, 0x07u, 0x38u, 0x04u, 60u };
    run_air_repeats(&l, FPVOS_LINK_REPEAT, mode_no, AR8030_CMD_VIDEO_MODE, mode_tail, sizeof mode_tail);
    assert(l.mode_left == 0u);

    fpvos_link_ask_keyframe(&l);
    run_air_repeats(&l, FPVOS_LINK_REPEAT, l.key_no, AR8030_CMD_KEYFRAME, (const uint8_t[]){ 1u }, 1u);
    assert(l.key_left == 0u);

    fpvos_link_ask_power(&l, 400u);
    const uint8_t pwr_no = l.power_no;
    run_air_repeats(&l, FPVOS_LINK_REPEAT, pwr_no, AR8030_CMD_POWER, (const uint8_t[]){ 0x90u, 0x01u }, 2u);
    assert(l.power_left == 0u);

    fpvos_link_ask_low(&l, 1);
    run_air_repeats(&l, FPVOS_LINK_REPEAT, l.low_no, AR8030_CMD_STANDBY, (const uint8_t[]){ 1u }, 1u);
    assert(l.low_left == 0u);

    fpvos_link_ask_set(&l, 0x22u, (const uint8_t[]){ 0x64, 0 }, 2u);
    const uint8_t set_no = l.set_no;
    run_air_repeats(&l, FPVOS_LINK_REPEAT, set_no, 0x22u, (const uint8_t[]){ 0x64, 0 }, 2u);
    assert(l.set_left == 0u);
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
    expect_ctl_power_docs(ctl, 16);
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