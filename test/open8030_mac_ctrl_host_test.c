/*
 * open8030_mac_ctrl_host_test.c — AP control, PHY check, port-0 command codec.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* Characterization fixture: AP full layout matches open8030_parse_ap_full field decode. */
static uint8_t build_ap_full(uint8_t *buf, size_t cap, uint8_t declared, uint8_t seq,
                             uint8_t mode_relay_acq, uint8_t slot_bitmap,
                             uint8_t rx_ch, uint8_t tx_ch, const uint8_t peer_id[4],
                             const uint16_t slot_records[8], uint32_t ext_bitmap) {
    assert(cap >= (size_t)declared);
    memset(buf, 0, cap);
    buf[0] = declared;
    buf[1] = seq;
    buf[3] = mode_relay_acq;
    buf[4] = slot_bitmap;
    buf[6] = rx_ch;
    buf[7] = tx_ch;
    memcpy(buf + 8, peer_id, 4);
    for (int i = 0; i < 8; i++) ref_wr_le16(buf + 12 + i * 2, slot_records[i]);
    ref_wr_le32(buf + 28, ext_bitmap);
    uint8_t acc = 0u;
    for (uint8_t i = 0; i < declared; i++) {
        uint8_t b = (i == 2u) ? 0u : buf[i];
        acc = open8030_crc8_step((uint8_t)(acc ^ b));
    }
    buf[2] = acc;
    return declared;
}

static void test_ap_full_parse_errors(void) {
    uint8_t buf[210];
    open8030_ap_full_ctrl fc;

    assert(open8030_parse_ap_full(NULL, 32u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 31u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 201u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 32u, NULL) == -1);

    build_ap_full(buf, sizeof buf, 32u, 1u, 0x01u, 0u, 10u, 11u,
                  (const uint8_t[]){ 1, 2, 3, 4 }, (const uint16_t[8]){ 0 }, 0u);
    buf[0] = 31u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);
    build_ap_full(buf, sizeof buf, 32u, 1u, 0x01u, 0u, 10u, 11u,
                  (const uint8_t[]){ 1, 2, 3, 4 }, (const uint16_t[8]){ 0 }, 0u);
    assert(open8030_parse_ap_full(buf, 31u, &fc) == -1); /* len below minimum 32 */
    build_ap_full(buf, sizeof buf, 40u, 1u, 0x01u, 0u, 0u, 0u,
                  (const uint8_t[]){ 1, 2, 3, 4 }, (const uint16_t[8]){ 0 }, 0u);
    assert(open8030_parse_ap_full(buf, 35u, &fc) == -2); /* declared (40) > len */

    build_ap_full(buf, sizeof buf, 32u, 2u, 0x21u, 0xffu, 5u, 6u,
                  (const uint8_t[]){ 0xa, 0xb, 0xc, 0xd },
                  (const uint16_t[8]){ 0x0100, 0, 0, 0, 0, 0, 0, 0 }, 0u);
    buf[2] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -3);

    build_ap_full(buf, sizeof buf, 32u, 3u, 0u, 0u, 0u, 0u,
                  (const uint8_t[]){ 0, 0, 0, 0 }, (const uint16_t[8]){ 0 }, 0x30u);
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -4);
}

static void test_ap_full_field_decode(void) {
    uint8_t buf[64];
    const uint16_t slots[8] = { 0x4202, 0x1111, 0, 0, 0, 0, 0, 0 };
    const uint8_t peer[4] = { 0x66, 0x00, 0x00, 0x00 };
    build_ap_full(buf, sizeof buf, 32u, 9u, 0x40u, 0x01u, 23u, 24u, peer, slots, 0x08u);

    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == 0);
    assert(fc.length == 32u);
    assert(fc.seq == 9u);
    assert(fc.mode == 0u);
    assert(fc.relay == 0u);
    assert(fc.acq_flag == 1u);
    assert(fc.slot_bitmap == 0x01u);
    assert(fc.rx_channel == 23u && fc.tx_channel == 24u);
    assert(memcmp(fc.peer_id, peer, 4) == 0);
    assert(fc.slot_records[0] == 0x4202u);
    assert(fc.ext_bitmap == 0x08u);
}

static void test_ap_full_mode_relay_and_max_length(void) {
    uint8_t buf[200];
    memset(buf, 0xcc, sizeof buf);
    const uint8_t peer[4] = { 0x01, 0x02, 0x03, 0x04 };
    /* mode=2 (bits 0..1), relay=1 (bit 5), acq=0 */
    build_ap_full(buf, sizeof buf, 200u, 0x7eu, 0x22u, 0xfeu, 7u, 8u, peer,
                  (const uint16_t[8]){ 0, 0, 0, 0, 0, 0, 0, 0 }, 0x2fu);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, 200u, &fc) == 0);
    assert(fc.length == 200u);
    assert(fc.seq == 0x7eu);
    assert(fc.mode == 2u);
    assert(fc.relay == 1u);
    assert(fc.rx_channel == 7u && fc.tx_channel == 8u);
}

static void test_ap_full_crc_scan_respects_declared_not_buffer_len(void) {
    uint8_t buf[48];
    memset(buf, 0, sizeof buf);
    build_ap_full(buf, sizeof buf, 32u, 4u, 0u, 0u, 1u, 2u,
                  (const uint8_t[]){ 9, 9, 9, 9 }, (const uint16_t[8]){ 0 }, 0u);
    memset(buf + 32, 0xff, 16u);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);
    buf[35] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);
    buf[2] ^= 1u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == -3);
}

static void test_ap_compact_errors_and_fields(void) {
    uint8_t compact[6] = { 0x26u, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    open8030_ap_compact_ctrl cc;

    assert(open8030_parse_ap_compact(NULL, 6u, &cc) == -1);
    assert(open8030_parse_ap_compact(compact, 5u, &cc) == -1);
    assert(open8030_parse_ap_compact(compact, 7u, &cc) == -1);
    assert(open8030_parse_ap_compact(compact, 6u, NULL) == -1);

    assert(open8030_parse_ap_compact(compact, sizeof compact, &cc) == 0);
    assert(cc.seq == 0x07);
    assert(cc.token == 0xab);
    assert(cc.state == 2);
    assert(cc.slot_flag == 1);
    assert(cc.status_flags == 5);
    assert(cc.power_index == (uint8_t)(((0x55u >> 3) & 0x1fu) | 0x20u));

    compact[0] ^= 1u;
    assert(open8030_parse_ap_compact(compact, sizeof compact, &cc) == -2);
}

static void test_phy_ctrl_check(void) {
    uint8_t zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(zero) == 0x1eu);

    uint8_t msg[7] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07 };
    uint8_t tail = (uint8_t)(msg[6] | 0xf0u);
    uint8_t acc = open8030_crc8_update(0u, msg + 1, 5u);
    uint8_t expect = open8030_crc8_step((uint8_t)(acc ^ tail));
    assert(open8030_phy_ctrl_check(msg) == expect);

    msg[6] = 0x80;
    tail = (uint8_t)(msg[6] | 0xf0u);
    acc = open8030_crc8_update(0u, msg + 1, 5u);
    expect = open8030_crc8_step((uint8_t)(acc ^ tail));
    assert(open8030_phy_ctrl_check(msg) == expect);
}

static void test_port0_encode_parse_errors(void) {
    uint8_t buf[140];
    uint8_t payload[128];
    memset(payload, 0u, sizeof payload);

    assert(open8030_port0_encode(1, NULL, 1, buf, sizeof buf) == -1);
    assert(open8030_port0_encode(1, payload, 1, NULL, sizeof buf) == -1);
    assert(open8030_port0_encode(1, payload, 129u, buf, sizeof buf) == -1);
    assert(open8030_port0_encode(1, NULL, 0, buf, sizeof buf) == 4);

    int n = open8030_port0_encode(2, payload, 128u, buf, sizeof buf);
    assert(n == 132);
    assert(open8030_port0_encode(2, payload, 128u, buf, 131u) == -2);
}

static void test_port0_truncated_frame_returns_minus_four(void) {
    uint8_t pay[8];
    memset(pay, 0xaa, sizeof pay);
    uint8_t enc[16];
    int n = open8030_port0_encode(5u, pay, (uint8_t)sizeof pay, enc, sizeof enc);
    assert(n == 4 + (int)sizeof pay);
    open8030_port0_cmd cmd;
    assert(open8030_port0_parse(enc, 3u, &cmd, NULL) == -1);
    assert(open8030_port0_parse(enc, (size_t)n - 1u, &cmd, NULL) == -4);
    assert(open8030_port0_parse(enc, (size_t)n, &cmd, NULL) == 0);
}

static void test_port0_xor_roundtrip_and_sequence(void) {
    for (uint8_t cmd = 0; cmd < 16u; cmd++) {
        uint8_t pay[16];
        for (size_t i = 0; i < sizeof pay; i++) pay[i] = (uint8_t)(cmd + i);
        uint8_t enc[32];
        int n = open8030_port0_encode(cmd, pay, (uint8_t)sizeof pay, enc, sizeof enc);
        assert(n == 4 + (int)sizeof pay);
        assert(enc[0] == OPEN8030_CMD_MAGIC && enc[1] == cmd && enc[2] == sizeof pay);

        open8030_port0_cmd parsed;
        assert(open8030_port0_parse(enc, 3u, &parsed, NULL) == -1);
        assert(open8030_port0_parse(enc, (size_t)n, &parsed, NULL) == 0);
        assert(parsed.cmd == cmd && parsed.length == sizeof pay);
        assert(memcmp(parsed.payload, pay, sizeof pay) == 0);

        enc[0] = 0x4bu;
        assert(open8030_port0_parse(enc, (size_t)n, &parsed, NULL) == -2);
        enc[0] = OPEN8030_CMD_MAGIC;
        enc[2] = 129u;
        assert(open8030_port0_parse(enc, (size_t)n, &parsed, NULL) == -3);
        enc[2] = (uint8_t)sizeof pay;
        enc[3] ^= 1u;
        assert(open8030_port0_parse(enc, (size_t)n, &parsed, NULL) == -5);

        size_t consumed = 999u;
        enc[3] ^= 1u;
        assert(open8030_port0_parse(enc, (size_t)n, &parsed, &consumed) == 0);
        assert(consumed == (size_t)n);

        enc[n] = 0xff;
        consumed = 0u;
        assert(open8030_port0_parse(enc, (size_t)n + 1u, &parsed, &consumed) == 0);
        assert(consumed == (size_t)n);
    }
}

static void test_port0_empty_payload_null_pointer(void) {
    uint8_t buf[8];
    int n = open8030_port0_encode(4u, NULL, 0u, buf, sizeof buf);
    assert(n == 4);
    open8030_port0_cmd cmd;
    assert(open8030_port0_parse(buf, (size_t)n, &cmd, NULL) == 0);
    assert(cmd.length == 0u && cmd.payload == NULL);
}

int main(void) {
    test_ap_full_parse_errors();
    test_ap_full_field_decode();
    test_ap_full_mode_relay_and_max_length();
    test_ap_full_crc_scan_respects_declared_not_buffer_len();
    test_ap_compact_errors_and_fields();
    test_phy_ctrl_check();
    test_port0_encode_parse_errors();
    test_port0_truncated_frame_returns_minus_four();
    test_port0_xor_roundtrip_and_sequence();
    test_port0_empty_payload_null_pointer();
    printf("open8030_mac_ctrl_host_test: all tests passed\n");
    return 0;
}