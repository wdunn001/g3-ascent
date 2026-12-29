/*
 * open8030_mac_ctrl_host_test.c — AP control, PHY check, port-0 command codec.
 *
 * AP-full wire bytes are built in-test using the codec CRC-8 rule (byte 2 zeroed
 * in the scan); field offsets are not documented in include/. Compact frames use
 * open8030_crc8_update like test/open8030_mac_test.c.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

static void ap_full_build_min32(uint8_t *buf) {
    memset(buf, 0, 32u);
    buf[0] = 32u;
    buf[1] = 9u;
    buf[3] = 0x40u;
    buf[4] = 0x01u;
    buf[6] = 23u;
    buf[7] = 24u;
    buf[8] = 0x66u;
    ref_wr_le16(buf + 12, 0x4202u);
    ref_wr_le32(buf + 28, 0x08u);
    ref_ap_full_store_crc8(buf, 32u);
}

static void test_ap_full_parse_errors(void) {
    uint8_t buf[210];
    open8030_ap_full_ctrl fc;

    assert(open8030_parse_ap_full(NULL, 32u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 31u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 201u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 32u, NULL) == -1);

    ap_full_build_min32(buf);
    buf[0] = 31u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);

    ap_full_build_min32(buf);
    buf[0] = 40u;
    assert(open8030_parse_ap_full(buf, 35u, &fc) == -2);

    ap_full_build_min32(buf);
    buf[0] = 33u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);

    ap_full_build_min32(buf);
    buf[2] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -3);

    ap_full_build_min32(buf);
    ref_wr_le32(buf + 28, 0x30u);
    ref_ap_full_store_crc8(buf, 32u);
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -4);
}

static void test_ap_full_roundtrip_like_upstream_test(void) {
    uint8_t full[32];
    memset(full, 0, sizeof full);
    full[0] = 32;
    full[1] = 9;
    full[3] = 0x40;
    full[4] = 0x01;
    full[6] = 23;
    full[7] = 23;
    full[8] = 0x66;
    ref_wr_le16(full + 12, 0x4202u);
    ref_ap_full_store_crc8(full, 32u);

    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(full, sizeof full, &fc) == 0);
    assert(fc.length == 32u);
    assert(fc.seq == 9u);
    assert(fc.rx_channel == 23u && fc.tx_channel == 23u);
    assert(fc.slot_records[0] == 0x4202u);
}

static void test_ap_full_crc_scan_respects_declared_not_buffer_len(void) {
    uint8_t buf[48];
    ap_full_build_min32(buf);
    memset(buf + 32, 0xff, 16u);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);

    buf[35] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);

    ap_full_build_min32(buf);
    memset(buf + 32, 0xff, 16u);
    buf[2] ^= 1u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == -3);
}

static void test_ap_full_max_declared_length_boundary(void) {
    uint8_t buf[200];
    memset(buf, 0, sizeof buf);
    buf[0] = 200u;
    buf[1] = 0x7eu;
    buf[6] = 7u;
    buf[7] = 8u;
    ref_ap_full_store_crc8(buf, 200u);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == 0);
    assert(fc.length == 200u);
    assert(fc.seq == 0x7eu);
}

static void test_ap_compact_errors_and_fields(void) {
    uint8_t compact[6] = { 0x00, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    compact[0] = open8030_crc8_update(0u, compact + 1, 5u);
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

static void test_phy_ctrl_documented_zero_vector(void) {
    static const uint8_t k_zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(k_zero) == 0x1eu);
}

static void test_port0_encode_parse_errors(void) {
    uint8_t buf[140];
    uint8_t payload[128];
    memset(payload, 0u, sizeof payload);
    open8030_port0_cmd cmd;

    assert(open8030_port0_parse(NULL, 4u, &cmd, NULL) == -1);
    assert(open8030_port0_parse(buf, 4u, NULL, NULL) == -1);

    assert(open8030_port0_encode(1, NULL, 1, buf, sizeof buf) == -1);
    assert(open8030_port0_encode(1, payload, 1, NULL, sizeof buf) == -1);
    assert(open8030_port0_encode(1, payload, 129u, buf, sizeof buf) == -1);
    assert(open8030_port0_encode(1, NULL, 0, buf, sizeof buf) == 4);

    int n = open8030_port0_encode(2, payload, 128u, buf, sizeof buf);
    assert(n == 132);
    assert(open8030_port0_parse(buf, (size_t)n, &cmd, NULL) == 0);
    assert(cmd.cmd == 2u && cmd.length == 128u);
    assert(memcmp(cmd.payload, payload, 128u) == 0);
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

static void test_port0_xor_roundtrip_and_tamper(void) {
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

    static const uint8_t ack_payload[1] = { 0x1eu };
    uint8_t enc[8];
    n = open8030_port0_encode(4u, ack_payload, 1u, enc, sizeof enc);
    assert(n == 5);
    assert(open8030_port0_parse(enc, (size_t)n, &cmd, NULL) == 0);
    assert(cmd.cmd == 4u && cmd.length == 1u && cmd.payload[0] == 0x1eu);
}

int main(void) {
    test_ap_full_parse_errors();
    test_ap_full_roundtrip_like_upstream_test();
    test_ap_full_crc_scan_respects_declared_not_buffer_len();
    test_ap_full_max_declared_length_boundary();
    test_ap_compact_errors_and_fields();
    test_phy_ctrl_documented_zero_vector();
    test_port0_encode_parse_errors();
    test_port0_truncated_frame_returns_minus_four();
    test_port0_xor_roundtrip_and_tamper();
    test_port0_empty_payload_null_pointer();
    printf("open8030_mac_ctrl_host_test: all tests passed\n");
    return 0;
}