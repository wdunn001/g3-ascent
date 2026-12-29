/*
 * open8030_mac_ctrl_host_test.c — AP control, PHY check, port-0 command codec.
 *
 * AP-full and compact wire bytes marked characterization were computed offline;
 * layout follows field placements implied by open8030_ap_full_ctrl /
 * open8030_ap_compact_ctrl in include/open8030_mac.h. CRC-8 validity is not from
 * an external spec in this checkout.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* Characterization: 32-byte AP full (seq 9, acq, channels 23/24, slot record). */
static const uint8_t k_ap_full_field_decode[32] = {
    0x20u, 0x09u, 0x08u, 0x40u, 0x01u, 0x00u, 0x17u, 0x18u,
    0x66u, 0x00u, 0x00u, 0x00u, 0x02u, 0x42u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x08u, 0x00u, 0x00u, 0x00u,
};

/* Characterization: declared length 40, buffer holds 48 bytes (tail ignored by CRC scan). */
static const uint8_t k_ap_full_declared_40[48] = {
    0x28u, 0x01u, 0x17u, 0x00u, 0x00u, 0x00u, 0x01u, 0x02u,
    0x01u, 0x02u, 0x03u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu,
};

static const uint8_t k_ap_full_crc_scan[32] = {
    0x20u, 0x04u, 0x0fu, 0x00u, 0x00u, 0x00u, 0x01u, 0x02u,
    0x09u, 0x09u, 0x09u, 0x09u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
};

static const uint8_t k_ap_full_ext_30[32] = {
    0x20u, 0x03u, 0x31u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x30u, 0x00u, 0x00u, 0x00u,
};

static const uint8_t k_ap_full_ext_40[32] = {
    0x20u, 0x03u, 0x2du, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x40u, 0x00u, 0x00u, 0x00u,
};

static const uint8_t k_ap_full_200[200] = {
    0xc8u, 0x7eu, 0x1bu, 0x22u, 0xfeu, 0x00u, 0x07u, 0x08u,
    0x01u, 0x02u, 0x03u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x2fu, 0x00u, 0x00u, 0x00u,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
};

static void test_ap_full_parse_errors(void) {
    uint8_t buf[210];
    open8030_ap_full_ctrl fc;

    assert(open8030_parse_ap_full(NULL, 32u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 31u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 201u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 32u, NULL) == -1);

    memcpy(buf, k_ap_full_field_decode, 32u);
    buf[0] = 31u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);

    memcpy(buf, k_ap_full_crc_scan, 32u);
    assert(open8030_parse_ap_full(buf, 31u, &fc) == -1);

    memcpy(buf, k_ap_full_declared_40, 40u);
    assert(open8030_parse_ap_full(buf, 35u, &fc) == -2);

    memcpy(buf, k_ap_full_field_decode, 32u);
    buf[0] = 33u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);

    memcpy(buf, k_ap_full_crc_scan, 32u);
    buf[2] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -3);

    memcpy(buf, k_ap_full_ext_30, 32u);
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -4);
    memcpy(buf, k_ap_full_ext_40, 32u);
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -4);
}

static void test_ap_full_field_decode(void) {
    uint8_t buf[32];
    memcpy(buf, k_ap_full_field_decode, sizeof buf);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == 0);
    assert(fc.length == 32u);
    assert(fc.seq == 9u);
    assert(fc.mode == 0u);
    assert(fc.relay == 0u);
    assert(fc.acq_flag == 1u);
    assert(fc.slot_bitmap == 0x01u);
    assert(fc.rx_channel == 23u && fc.tx_channel == 24u);
    assert(fc.peer_id[0] == 0x66u);
    assert(fc.slot_records[0] == 0x4202u);
    assert(fc.ext_bitmap == 0x08u);
}

static void test_ap_full_mode_relay_and_max_length(void) {
    uint8_t buf[200];
    memcpy(buf, k_ap_full_200, sizeof buf);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == 0);
    assert(fc.length == 200u);
    assert(fc.seq == 0x7eu);
    assert(fc.mode == 2u);
    assert(fc.relay == 1u);
    assert(fc.rx_channel == 7u && fc.tx_channel == 8u);
    assert(fc.ext_bitmap == 0x2fu);
}

static void test_ap_full_crc_scan_respects_declared_not_buffer_len(void) {
    uint8_t buf[48];
    memcpy(buf, k_ap_full_crc_scan, 32u);
    memset(buf + 32, 0xff, 16u);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);
    buf[35] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);
    buf[2] ^= 1u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == -3);
}

static void test_ap_compact_errors_and_fields(void) {
    static const uint8_t k_compact[6] = { 0x26u, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    uint8_t compact[6];
    memcpy(compact, k_compact, sizeof compact);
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

/*
 * Characterization PHY checksums (offline): all-zero -> 0x1e; two non-zero bodies.
 */
static void test_phy_ctrl_check(void) {
    static const uint8_t k_zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(k_zero) == 0x1eu);

    static const uint8_t k_msg_a[7] = { 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x07u };
    assert(open8030_phy_ctrl_check(k_msg_a) == 0x01u);

    static const uint8_t k_msg_b[7] = { 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x80u };
    assert(open8030_phy_ctrl_check(k_msg_b) == 0x1du);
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

/* Golden XOR bytes (offline) for empty-header port-0 frames with 16-byte payload. */
static void test_port0_xor_byte_golden(void) {
    static const struct {
        uint8_t cmd;
        uint8_t want_xor;
    } k_rows[] = {
        { 0u, 0x5au },
        { 5u, 0x4fu },
        { 15u, 0x45u },
    };
    uint8_t pay[16];
    uint8_t enc[32];
    for (size_t i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++) {
        for (size_t j = 0; j < sizeof pay; j++) pay[j] = (uint8_t)(k_rows[i].cmd + j);
        int n = open8030_port0_encode(k_rows[i].cmd, pay, (uint8_t)sizeof pay, enc, sizeof enc);
        assert(n == 4 + (int)sizeof pay);
        assert(enc[3] == k_rows[i].want_xor);
    }

    static const uint8_t k_cmd4_ack[] = { 0x4au, 0x04u, 0x01u, 0x51u, 0x1eu };
    open8030_port0_cmd parsed;
    assert(open8030_port0_parse(k_cmd4_ack, sizeof k_cmd4_ack, &parsed, NULL) == 0);
    assert(parsed.cmd == 4u && parsed.length == 1u && parsed.payload[0] == 0x1eu);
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
    test_port0_xor_byte_golden();
    test_port0_xor_roundtrip_and_tamper();
    test_port0_empty_payload_null_pointer();
    printf("open8030_mac_ctrl_host_test: all tests passed\n");
    return 0;
}