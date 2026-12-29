/*
 * open8030_mac_ctrl_host_test.c — AP control, PHY check, port-0 command codec.
 *
 * The frames are made up, not captured. Their fields and checks follow the protocol document
 * (see open8030_mac_test_common.h).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* The shortest full control: no extensions */
static const uint8_t k_ap_full_min32[32] = {
    0x20u, 0x09u, 0x05u, 0x40u, 0x01u, 0x00u, 0x17u, 0x17u,
    0x66u, 0x00u, 0x00u, 0x00u, 0x02u, 0x42u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
};

/* The same with extension bits 4 and 5 set. Bit 4 is not accepted, so nothing behind it is looked at. */
static const uint8_t k_ap_full_bad_ext_bitmap[32] = {
    0x20u, 0x09u, 0x09u, 0x40u, 0x01u, 0x00u, 0x17u, 0x17u,
    0x66u, 0x00u, 0x00u, 0x00u, 0x02u, 0x42u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x30u, 0x00u, 0x00u, 0x00u,
};

static void test_frames_checks_follow_the_document(void) {
    uint8_t buf[32];
    memcpy(buf, k_ap_full_min32, sizeof buf);
    ref_seal_ap_full(buf);
    assert(buf[2] == k_ap_full_min32[2]);
    memcpy(buf, k_ap_full_bad_ext_bitmap, sizeof buf);
    ref_seal_ap_full(buf);
    assert(buf[2] == k_ap_full_bad_ext_bitmap[2]);
}

/* Every field of the document's table with a value of its own */
static void test_ap_full_fields(void) {
    static const uint8_t k_frame[33] = {
        0x21u, 0x5cu, 0x18u, 0x62u, 0xa5u, 0x77u, 0x03u, 0x29u, /* mode 2, relay, bit 6; byte 5 is not interpreted */
        0x11u, 0x22u, 0x33u, 0x44u,
        0x01u, 0x10u, 0x02u, 0x20u, 0x04u, 0x30u, 0x06u, 0x40u,
        0x03u, 0x50u, 0x05u, 0x60u, 0x07u, 0x70u, 0x00u, 0x80u,
        0x20u, 0x00u, 0x00u, 0x00u, 0x5au, /* extension 5: one byte */
    };
    static const uint8_t k_peer[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
    static const uint16_t k_slots[8] = { 0x1001u, 0x2002u, 0x3004u, 0x4006u, 0x5003u, 0x6005u, 0x7007u, 0x8000u };
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(k_frame, sizeof k_frame, &fc) == 0);
    assert(fc.length == 33u && fc.seq == 0x5cu);
    assert(fc.mode == 2u && fc.relay == 1u && fc.acq_flag == 1u);
    assert(fc.slot_bitmap == 0xa5u);
    assert(fc.rx_channel == 3u && fc.tx_channel == 41u);
    assert(memcmp(fc.peer_id, k_peer, sizeof k_peer) == 0);
    for (int i = 0; i < 8; i++) assert(fc.slot_records[i] == k_slots[i]);
    assert(fc.ext_bitmap == 0x20u);

    /* Byte 3 one field at a time; its other bits belong to none of them */
    static const struct { uint8_t byte3, mode, relay, acq; } k_flags[] = {
        { 0x01u, 1u, 0u, 0u }, { 0x03u, 3u, 0u, 0u }, { 0x20u, 0u, 1u, 0u }, { 0x40u, 0u, 0u, 1u }, { 0x9cu, 0u, 0u, 0u },
    };
    for (size_t i = 0; i < sizeof k_flags / sizeof k_flags[0]; i++) {
        uint8_t buf[33];
        memcpy(buf, k_frame, sizeof buf);
        buf[3] = k_flags[i].byte3;
        ref_seal_ap_full(buf);
        assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == 0);
        assert(fc.mode == k_flags[i].mode && fc.relay == k_flags[i].relay && fc.acq_flag == k_flags[i].acq);
    }
}

/* Extension 3 without its count byte: the codec leaves the extensions to its caller and takes the frame. */
static void test_ap_full_extension_missing(void) {
    uint8_t buf[32];
    memcpy(buf, k_ap_full_min32, sizeof buf);
    buf[2] = 0x07u;
    buf[28] = 0x08u;
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == 0);
    assert(fc.length == 32u && fc.ext_bitmap == 0x08u);
}

/* "Only extension bits 0, 1, 2, 3 and 5 are accepted". That the codec takes the zeros behind the extension too,
 * and what it returns, are its own behaviour. */
static void test_ap_full_extension_bits(void) {
    for (unsigned bit = 0u; bit < 32u; bit++) {
        uint8_t buf[64] = { 64u };
        ref_wr_le32(buf + 28, UINT32_C(1) << bit);
        ref_seal_ap_full(buf);
        open8030_ap_full_ctrl fc;
        const int known = bit <= 3u || bit == 5u;
        assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == (known ? 0 : -4));
        if (known) assert(fc.ext_bitmap == UINT32_C(1) << bit);
    }
}

static void test_ap_full_parse_errors(void) {
    uint8_t buf[210];
    open8030_ap_full_ctrl fc;

    assert(open8030_parse_ap_full(NULL, 32u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 31u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 201u, &fc) == -1);
    assert(open8030_parse_ap_full(buf, 32u, NULL) == -1);

    memcpy(buf, k_ap_full_min32, 32u);
    buf[0] = 31u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);

    memcpy(buf, k_ap_full_min32, 32u);
    buf[0] = 40u;
    assert(open8030_parse_ap_full(buf, 35u, &fc) == -2);

    memcpy(buf, k_ap_full_min32, 32u);
    buf[0] = 33u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -2);

    memcpy(buf, k_ap_full_min32, 32u);
    buf[2] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -3);

    memcpy(buf, k_ap_full_bad_ext_bitmap, 32u);
    assert(open8030_parse_ap_full(buf, 32u, &fc) == -4);
}

static void test_ap_full_roundtrip_like_upstream_test(void) {
    uint8_t full[32];
    memcpy(full, k_ap_full_min32, sizeof full);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(full, sizeof full, &fc) == 0);
    assert(fc.length == 32u);
    assert(fc.seq == 9u);
    assert(fc.rx_channel == 23u && fc.tx_channel == 23u);
    assert(fc.slot_records[0] == 0x4202u);
}

static void test_ap_full_crc_scan_respects_declared_not_buffer_len(void) {
    uint8_t buf[48];
    memcpy(buf, k_ap_full_min32, 32u);
    memset(buf + 32, 0xff, 16u);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);

    buf[35] ^= 0x55u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == 0);

    memcpy(buf, k_ap_full_min32, 32u);
    memset(buf + 32, 0xff, 16u);
    buf[2] ^= 1u;
    assert(open8030_parse_ap_full(buf, 48u, &fc) == -3);
}

/* 200 bytes is the longest extent. No extension accounts for the zeros from byte 32 on; the codec takes them. */
static void test_ap_full_max_declared_length_boundary(void) {
    uint8_t buf[200];
    memset(buf, 0, sizeof buf);
    buf[0] = 200u;
    buf[1] = 0x7eu;
    buf[6] = 7u;
    buf[7] = 8u;
    ref_seal_ap_full(buf);
    assert(buf[2] == 0x08u);
    open8030_ap_full_ctrl fc;
    assert(open8030_parse_ap_full(buf, sizeof buf, &fc) == 0);
    assert(fc.length == 200u);
    assert(fc.seq == 0x7eu);
}

static void test_ap_compact_errors_and_fields(void) {
    uint8_t compact[6] = { 0x26u, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    open8030_ap_compact_ctrl cc;
    assert(ref_crc8(0u, compact + 1, 5u) == compact[0]);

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
    assert(cc.power_index == 42);

    compact[0] ^= 1u;
    assert(open8030_parse_ap_compact(compact, sizeof compact, &cc) == -2);

    /* The other way round, with the bits that are not interpreted set */
    uint8_t other[6] = { 0u, 0xf8u, 0x54u, 0xf9u, 0xaau, 0xfeu };
    other[0] = ref_crc8(0u, other + 1, 5u);
    assert(open8030_parse_ap_compact(other, sizeof other, &cc) == 0);
    assert(cc.seq == 0xf8u && cc.token == 0x54u && cc.state == 1u && cc.slot_flag == 0u);
    assert(cc.status_flags == 2u && cc.power_index == 21u);
}

/* Made up, by the document's rule for port 0: 4a ^ 04 ^ 01 ^ 1e = 51 */
static void test_port0_literal_command(void) {
    static const uint8_t k_wire_ack[5] = { 0x4au, 0x04u, 0x01u, 0x51u, 0x1eu };
    static const uint8_t k_payload[1] = { 0x1eu };
    uint8_t got[8];
    int n = open8030_port0_encode(4u, k_payload, 1u, got, sizeof got);
    assert(n == 5);
    assert(memcmp(got, k_wire_ack, sizeof k_wire_ack) == 0);

    open8030_port0_cmd cmd;
    assert(open8030_port0_parse(k_wire_ack, sizeof k_wire_ack, &cmd, NULL) == 0);
    assert(cmd.cmd == 4u);
    assert(cmd.length == 1u);
    assert(cmd.payload[0] == 0x1eu);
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
    test_frames_checks_follow_the_document();
    test_ap_full_fields();
    test_ap_full_extension_bits();
    test_ap_full_extension_missing();
    test_ap_full_parse_errors();
    test_ap_full_roundtrip_like_upstream_test();
    test_ap_full_crc_scan_respects_declared_not_buffer_len();
    test_ap_full_max_declared_length_boundary();
    test_ap_compact_errors_and_fields();
    test_port0_literal_command();
    test_port0_encode_parse_errors();
    test_port0_truncated_frame_returns_minus_four();
    test_port0_xor_roundtrip_and_tamper();
    test_port0_empty_payload_null_pointer();
    printf("open8030_mac_ctrl_host_test: all tests passed\n");
    return 0;
}
