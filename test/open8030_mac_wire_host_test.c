/*
 * open8030_mac_wire_host_test.c — 0x58 MAC parse/encode, sequences, padding, errors.
 *
 * Hand-built MAC wire bytes are characterization (descriptor packing and padding
 * rules are not documented in this tree). DEV uplink vector matches
 * test/open8030_mac_test.c / upstream wireless-protocol.md citation.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* fpvOS ground channel list (from service/open8030_mac.c table; spot-check only). */
static void test_channel_table_spot_checks(void) {
    assert(open8030_channel_freq_khz(0) == 4915000u);
    assert(open8030_channel_freq_khz(23) == 5740000u);
    assert(open8030_channel_freq_khz(41) == 6395000u);
    assert(open8030_channel_freq_khz(OPEN8030_CHANNEL_COUNT) == 0u);
    assert(open8030_channel_freq_khz(255) == 0u);
}

static void test_mac_parse_null_and_short(void) {
    uint8_t b[32] = { OPEN8030_MAC_MAGIC };
    open8030_mac_packet pkt;

    assert(open8030_mac_parse(NULL, 32u, &pkt) == -1);
    assert(open8030_mac_parse(b, 32u, NULL) == -1);
    assert(open8030_mac_parse(b, 7u, &pkt) == -1);
}

static void test_mac_parse_bad_magic_and_reserved(void) {
    uint8_t b[32];
    memset(b, 0, sizeof b);
    b[0] = OPEN8030_MAC_MAGIC;
    b[6] = 16u;
    open8030_mac_packet pkt;

    b[0] = 0x57u;
    assert(open8030_mac_parse(b, sizeof b, &pkt) == -2);
    b[0] = OPEN8030_MAC_MAGIC;
    b[1] = 1u;
    assert(open8030_mac_parse(b, sizeof b, &pkt) == -2);
}

/* Build a 0x58 header using only include/open8030_mac.h layout + ref CRC (no codec internals). */
static size_t ref_mac_wire_minimal(uint8_t *buf, size_t cap, uint8_t seq, uint8_t opaque) {
    assert(cap >= 8u);
    memset(buf, 0, 8u);
    buf[0] = OPEN8030_MAC_MAGIC;
    buf[4] = seq;
    buf[5] = opaque;
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, 8u));
    return 8u;
}

static size_t ref_mac_wire_one_payload(uint8_t *buf, size_t cap, uint8_t seq,
                                        uint8_t port, uint8_t flags, uint32_t plen,
                                        const uint8_t *payload) {
    assert(cap >= 12u + plen);
    memset(buf, 0, 12u + plen);
    buf[0] = OPEN8030_MAC_MAGIC;
    buf[4] = seq;
    buf[6] = 0u;
    buf[7] = 1u;
    const uint32_t desc = (plen << 12) | ((uint32_t)flags << 8) | (uint32_t)port;
    ref_wr_le32(buf + 8, desc);
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, 12u));
    if (plen > 0u && payload != NULL) memcpy(buf + 12u, payload, plen);
    return 12u + plen;
}

static void test_mac_independent_wire_builder_roundtrip(void) {
    uint8_t buf[64];
    open8030_mac_packet pkt;

    const size_t n0 = ref_mac_wire_minimal(buf, sizeof buf, 0x2au, 0x55u);
    assert(open8030_mac_parse(buf, n0, &pkt) == 0);
    assert(pkt.seq == 0x2au && pkt.opaque == 0x55u);
    assert(pkt.outband_len == 0u && pkt.outband == NULL);
    assert(pkt.payload_count == 0u && pkt.wire_len == 8u);

    static const uint8_t pay[] = { 0x11u, 0x22u, 0x33u };
    const size_t n1 = ref_mac_wire_one_payload(buf, sizeof buf, 0xfeu, 9u, 0x0cu, 3u, pay);
    assert(open8030_mac_parse(buf, n1, &pkt) == 0);
    assert(pkt.seq == 0xfeu && pkt.payload_count == 1u);
    assert(pkt.payloads[0].port == 9u && pkt.payloads[0].flags == 0x0cu);
    assert(pkt.payloads[0].length == 3u);
    assert(memcmp(pkt.payloads[0].data, pay, 3) == 0);
    assert(pkt.wire_len == n1);
}

static void test_mac_parse_descriptor_count_and_header_len(void) {
    uint8_t b[128];
    open8030_mac_packet pkt;

    memset(b, 0, sizeof b);
    b[0] = OPEN8030_MAC_MAGIC;
    b[7] = OPEN8030_MAX_DESCRIPTORS + 1u;
    assert(open8030_mac_parse(b, sizeof b, &pkt) == -3);

    static const uint8_t k_hdr_four_desc[24] = {
        0x58u, 0x00u, 0x8fu, 0xbau, 0x00u, 0x00u, 0x00u, 0x04u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    };
    memcpy(b, k_hdr_four_desc, sizeof k_hdr_four_desc);
    assert(open8030_mac_parse(b, 23u, &pkt) == -4);
    assert(open8030_mac_parse(b, 11u, &pkt) == -4);
}

/* Characterization: two-payload MAC with 16-byte outband (37 bytes total). */
static const uint8_t k_mac_two_payload[37] = {
    0x58u, 0x00u, 0x5cu, 0x4du, 0xa5u, 0x11u, 0x10u, 0x02u,
    0x01u, 0x25u, 0x00u, 0x00u, 0x02u, 0x39u, 0x00u, 0x00u,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
    0xdeu, 0xadu, 0xbeu, 0xefu, 0x00u,
};

static const uint8_t k_mac_payload_40_short[52] = {
    0x58u, 0x00u, 0x95u, 0x9bu, 0x00u, 0x00u, 0x00u, 0x01u,
    0x01u, 0x85u, 0x02u, 0x00u, 0xa5u, 0xa5u, 0xa5u, 0xa5u,
    0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u,
    0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u,
    0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u,
    0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u, 0xa5u,
    0xa5u, 0xa5u, 0xa5u, 0xa5u,
};

static const uint8_t k_mac_ob1_pad[16] = {
    0x58u, 0x00u, 0x9au, 0x59u, 0x01u, 0x00u, 0x01u, 0x01u,
    0x00u, 0x00u, 0x00u, 0x00u, 0xaau, 0x00u, 0x00u, 0x00u,
};

static const uint8_t k_mac_sixteen_zero_payloads[72] = {
    0x58u, 0x00u, 0x42u, 0x34u, 0xfeu, 0x00u, 0x00u, 0x10u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u,
    0x02u, 0x00u, 0x00u, 0x00u, 0x03u, 0x00u, 0x00u, 0x00u,
    0x04u, 0x00u, 0x00u, 0x00u, 0x05u, 0x00u, 0x00u, 0x00u,
    0x06u, 0x00u, 0x00u, 0x00u, 0x07u, 0x00u, 0x00u, 0x00u,
    0x08u, 0x00u, 0x00u, 0x00u, 0x09u, 0x00u, 0x00u, 0x00u,
    0x0au, 0x00u, 0x00u, 0x00u, 0x0bu, 0x00u, 0x00u, 0x00u,
    0x0cu, 0x00u, 0x00u, 0x00u, 0x0du, 0x00u, 0x00u, 0x00u,
    0x0eu, 0x00u, 0x00u, 0x00u, 0x0fu, 0x00u, 0x00u, 0x00u,
};

static const uint8_t k_mac_hdr_outband17[16] = {
    0x58u, 0x00u, 0xcdu, 0x65u, 0x00u, 0x00u, 0x11u, 0x02u,
    0x01u, 0x25u, 0x00u, 0x00u, 0x02u, 0x39u, 0x00u, 0x00u,
};

static void test_mac_parse_crc_outband_payload_errors(void) {
    uint8_t buf[96];
    open8030_mac_packet pkt;

    memcpy(buf, k_mac_two_payload, sizeof k_mac_two_payload);
    assert(open8030_mac_parse(buf, sizeof k_mac_two_payload, &pkt) == 0);
    assert(pkt.seq == 0xa5u && pkt.opaque == 0x11u);
    assert(pkt.outband_len == 16u && pkt.outband == buf + 16u);
    assert(pkt.payload_count == 2u);
    assert(pkt.payloads[0].port == 1u && pkt.payloads[0].flags == 5u && pkt.payloads[0].length == 2u);
    assert(pkt.payloads[1].port == 2u && pkt.payloads[1].flags == 9u && pkt.payloads[1].length == 3u);
    assert(pkt.wire_len == sizeof k_mac_two_payload);
    assert(pkt.payloads[0].data[0] == 0xdeu && pkt.payloads[0].data[1] == 0xadu);

    buf[2] ^= 1u;
    assert(open8030_mac_parse(buf, sizeof k_mac_two_payload, &pkt) == -5);

    memcpy(buf, k_mac_hdr_outband17, sizeof k_mac_hdr_outband17);
    const size_t hdr = 8u + 8u;
    const size_t need_ob = hdr + 20u;
    assert(open8030_mac_parse(buf, need_ob - 1u, &pkt) == -6);

    assert(open8030_mac_parse(k_mac_payload_40_short, 50u, &pkt) == -7);
}

static void test_mac_outband_padding_and_zero_len_payload(void) {
    uint8_t buf[128];
    open8030_mac_packet pkt;

    memcpy(buf, k_mac_ob1_pad, sizeof k_mac_ob1_pad);
    assert(open8030_mac_parse(buf, sizeof k_mac_ob1_pad, &pkt) == 0);
    assert(pkt.wire_len == sizeof k_mac_ob1_pad);
    assert(pkt.payloads[0].length == 0u && pkt.payloads[0].data == NULL);

    memcpy(buf, k_mac_sixteen_zero_payloads, sizeof k_mac_sixteen_zero_payloads);
    assert(open8030_mac_parse(buf, sizeof k_mac_sixteen_zero_payloads, &pkt) == 0);
    assert(pkt.payload_count == 16u && pkt.wire_len == sizeof k_mac_sixteen_zero_payloads);
}

/* Characterization seq/opaque pairs on minimal 16-byte MAC headers (outband 8, zero payloads). */
static void test_mac_seq_opaque_bytes_passthrough(void) {
    static const struct {
        uint8_t seq;
        uint8_t opaque;
        uint8_t wire[16];
    } k_rows[] = {
        { 0u, 255u, { 0x58u, 0x00u, 0x74u, 0x93u, 0x00u, 0xffu, 0x08u, 0x00u,
                      0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u } },
        { 1u, 254u, { 0x58u, 0x00u, 0xf0u, 0xd2u, 0x01u, 0xfeu, 0x08u, 0x00u,
                      0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u } },
        { 127u, 128u, { 0x58u, 0x00u, 0xd6u, 0xf1u, 0x7fu, 0x80u, 0x08u, 0x00u,
                        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u } },
        { 254u, 1u, { 0x58u, 0x00u, 0x30u, 0x56u, 0xfeu, 0x01u, 0x08u, 0x00u,
                      0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u } },
        { 255u, 0u, { 0x58u, 0x00u, 0xb4u, 0x17u, 0xffu, 0x00u, 0x08u, 0x00u,
                      0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u } },
    };
    uint8_t buf[16];
    open8030_mac_packet pkt;
    for (size_t i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++) {
        memcpy(buf, k_rows[i].wire, sizeof buf);
        assert(open8030_mac_parse(buf, sizeof buf, &pkt) == 0);
        assert(pkt.seq == k_rows[i].seq);
        assert(pkt.opaque == k_rows[i].opaque);
    }
}

static void test_encode_dev_errors_and_bounds(void) {
    open8030_dev_report rep = { .state = 1, .slot = 0, .local_id = { 1, 2, 3, 4 } };
    uint8_t out[300];

    assert(open8030_encode_dev_packet(0, NULL, 0, NULL, 0, out, sizeof out) == -1);
    assert(open8030_encode_dev_packet(0, &rep, 0, NULL, 0, NULL, sizeof out) == -1);

    uint8_t payload[133];
    memset(payload, 0, sizeof payload);
    assert(open8030_encode_dev_packet(0, &rep, 0, payload, 133u, out, sizeof out) == -2);
    assert(open8030_encode_dev_packet(0, &rep, 0, NULL, 1u, out, sizeof out) == -2);

    assert(open8030_encode_dev_packet(0, &rep, 0, NULL, 0, out, 23u) == -3);
    int n = open8030_encode_dev_packet(0, &rep, 0, NULL, 0, out, 24u);
    assert(n == 24);
}

/*
 * Golden 16-byte DEV report body (offline CRC 0x8423) inside a seq-9 MAC packet.
 */
static void test_encode_dev_report_fields_and_inner_crc(void) {
    static const uint8_t k_golden_pkt[24] = {
        0x58u, 0x00u, 0xbau, 0x25u, 0x09u, 0x00u, 0x10u, 0x00u,
        0x10u, 0x00u, 0x23u, 0x84u, 0x4eu, 0x11u, 0xe9u, 0x00u,
        0x10u, 0x20u, 0x30u, 0x40u, 0x00u, 0x00u, 0x00u, 0x00u,
    };
    open8030_dev_report rep = {
        .state = 2,
        .slot = 3,
        .pairing = 1,
        .rx_channel = 17,
        .slot_value = 41,
        .status_bits = 0xc0,
        .local_id = { 0x10, 0x20, 0x30, 0x40 },
    };
    uint8_t buf[64];
    const int n = open8030_encode_dev_packet(9u, &rep, 0, NULL, 0, buf, sizeof buf);
    assert(n == 24);
    assert(memcmp(buf, k_golden_pkt, sizeof k_golden_pkt) == 0);

    open8030_mac_packet pkt;
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(pkt.seq == 9u);

    buf[22] ^= 1u;
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(pkt.outband[2] == 0x23u && pkt.outband[3] == 0x84u);
    assert(pkt.outband[14] != k_golden_pkt[22]);

    rep.state = 0;
    assert(open8030_encode_dev_packet(0, &rep, 0, NULL, 0, buf, sizeof buf) > 0);
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(((pkt.outband[4] >> 2) & 0x0fu) == OPEN8030_SLOT_UNASSIGNED);
    assert((pkt.outband[6] & 0x3fu) == 0u);
}

static void test_encode_dev_max_payload_roundtrip(void) {
    uint8_t payload[132];
    for (size_t i = 0; i < sizeof payload; i++) payload[i] = (uint8_t)(i & 0xff);
    open8030_dev_report rep = {
        .state = 1, .slot = 1, .rx_channel = 0,
        .slot_value = 5, .status_bits = 0x40, .local_id = { 9, 8, 7, 6 },
    };
    uint8_t buf[256];
    int n = open8030_encode_dev_packet(0x7eu, &rep, 7u, payload, sizeof payload, buf, sizeof buf);
    assert(n == 8 + 4 + 16 + 132);
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(pkt.payload_count == 1u && pkt.payloads[0].port == 7u);
    assert(pkt.payloads[0].length == 132u);
    assert(memcmp(pkt.payloads[0].data, payload, 132) == 0);
}

static void test_encode_dev_offline_uplink_vector(void) {
    static const uint8_t want[24] = {
        0x58, 0x00, 0xcd, 0xd6, 0x00, 0x00, 0x10, 0x00,
        0x10, 0x00, 0xa0, 0xfc, 0x21, 0x02, 0x40, 0x00,
        0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00,
    };
    open8030_dev_report rep = {
        .state = 1,
        .slot = OPEN8030_SLOT_UNASSIGNED,
        .pairing = 0,
        .rx_channel = 2,
        .slot_value = 0x3f,
        .status_bits = 0x40,
        .local_id = { 0x01, 0x02, 0x03, 0x04 },
    };
    uint8_t got[32];
    int n = open8030_encode_dev_packet(0, &rep, 0, NULL, 0, got, sizeof got);
    assert(n == 24);
    assert(memcmp(got, want, sizeof want) == 0);
}

int main(void) {
    test_channel_table_spot_checks();
    test_mac_parse_null_and_short();
    test_mac_parse_bad_magic_and_reserved();
    test_mac_parse_descriptor_count_and_header_len();
    test_mac_independent_wire_builder_roundtrip();
    test_mac_parse_crc_outband_payload_errors();
    test_mac_outband_padding_and_zero_len_payload();
    test_mac_seq_opaque_bytes_passthrough();
    test_encode_dev_errors_and_bounds();
    test_encode_dev_report_fields_and_inner_crc();
    test_encode_dev_max_payload_roundtrip();
    test_encode_dev_offline_uplink_vector();
    printf("open8030_mac_wire_host_test: all tests passed\n");
    return 0;
}