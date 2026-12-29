/*
 * open8030_mac_wire_host_test.c — 0x58 MAC parse/encode, sequences, padding, errors.
 *
 * The descriptor word, the report's fields, "state 0 always reports slot 8" and the DEV uplink
 * vector are in the protocol document (see open8030_mac_test_common.h). Return codes are not:
 * the checks of them pin what the codec does.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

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

/* word = (length << 12) | (flags << 8) | port */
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

static size_t ref_mac_wire_outband_payloads(uint8_t *buf, size_t cap,
                                             uint8_t seq, uint8_t opaque, uint8_t outband_len,
                                             const uint8_t *outband,
                                             uint8_t payload_count,
                                             const open8030_payload *descs,
                                             const uint8_t *payload_blob) {
    assert(payload_count <= OPEN8030_MAX_DESCRIPTORS);
    const size_t hdr_len = 8u + (size_t)payload_count * 4u;
    const size_t outband_aligned = ((size_t)outband_len + 3u) & ~(size_t)3u;
    size_t pay_total = 0u;
    for (uint8_t i = 0; i < payload_count; i++) pay_total += descs[i].length;

    assert(cap >= hdr_len + outband_aligned + pay_total);
    memset(buf, 0, hdr_len + outband_aligned + pay_total);
    buf[0] = OPEN8030_MAC_MAGIC;
    buf[4] = seq;
    buf[5] = opaque;
    buf[6] = outband_len;
    buf[7] = payload_count;
    for (uint8_t i = 0; i < payload_count; i++) {
        const open8030_payload *d = &descs[i];
        const uint32_t desc = (d->length << 12) | ((uint32_t)d->flags << 8) | (uint32_t)d->port;
        ref_wr_le32(buf + 8u + (size_t)i * 4u, desc);
    }
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, hdr_len));
    if (outband_len > 0u && outband != NULL) memcpy(buf + hdr_len, outband, outband_len);
    size_t pos = hdr_len + outband_aligned;
    for (uint8_t i = 0; i < payload_count; i++) {
        const open8030_payload *d = &descs[i];
        if (d->length > 0u) {
            memcpy(buf + pos, payload_blob, d->length);
            payload_blob += d->length;
        }
        pos += d->length;
    }
    return pos;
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

/* The document's example: 03 a3 00 00 is port 3, flags 3 and 10 bytes. */
static void test_mac_documented_descriptor(void) {
    uint8_t buf[22] = { OPEN8030_MAC_MAGIC, 0u, 0u, 0u, 0x31u, 0u, 0u, 1u, 0x03u, 0xa3u, 0x00u, 0x00u,
                        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u };
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, 12u));
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(buf, sizeof buf, &pkt) == 0);
    assert(pkt.payload_count == 1u && pkt.wire_len == sizeof buf);
    assert(pkt.payloads[0].port == 3u && pkt.payloads[0].flags == 3u && pkt.payloads[0].length == 10u);
    assert(pkt.payloads[0].data == buf + 12);
}

static void test_mac_parse_descriptor_count_and_header_len(void) {
    uint8_t b[128];
    open8030_mac_packet pkt;

    memset(b, 0, sizeof b);
    b[0] = OPEN8030_MAC_MAGIC;
    b[7] = OPEN8030_MAX_DESCRIPTORS + 1u;
    assert(open8030_mac_parse(b, sizeof b, &pkt) == -3);

    const size_t n = ref_mac_wire_outband_payloads(
        b, sizeof b, 0u, 0u, 0u, NULL, 4u,
        (const open8030_payload[]){
            { 0, 0, 0, NULL },
            { 0, 0, 0, NULL },
            { 0, 0, 0, NULL },
            { 0, 0, 0, NULL },
        },
        NULL);
    assert(open8030_mac_parse(b, n - 1u, &pkt) == -4);
    assert(open8030_mac_parse(b, 11u, &pkt) == -4);
}

static void test_mac_parse_crc_outband_payload_errors(void) {
    uint8_t buf[96];
    open8030_mac_packet pkt;

    static const uint8_t ob[17] = {
        0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
        0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu, 0xccu,
        0xddu,
    };
    const open8030_payload descs[2] = {
        { 1u, 5u, 2u, NULL },
        { 2u, 9u, 3u, NULL },
    };
    static const uint8_t pay_blob[] = { 0xdeu, 0xadu, 0xbeu, 0xefu, 0x00u };
    const size_t total = ref_mac_wire_outband_payloads(
        buf, sizeof buf, 0xa5u, 0x11u, 16u, ob, 2u, descs, pay_blob);

    assert(open8030_mac_parse(buf, total, &pkt) == 0);
    assert(pkt.seq == 0xa5u && pkt.opaque == 0x11u);
    assert(pkt.outband_len == 16u);
    assert(pkt.payload_count == 2u);
    assert(pkt.wire_len == total);
    assert(memcmp(pkt.outband, ob, 16u) == 0);
    assert(pkt.payloads[0].port == 1u);
    assert(pkt.payloads[0].flags == 5u);
    assert(pkt.payloads[0].length == 2u);
    assert(memcmp(pkt.payloads[0].data, pay_blob, 2u) == 0);
    assert(pkt.payloads[1].port == 2u);
    assert(pkt.payloads[1].flags == 9u);
    assert(pkt.payloads[1].length == 3u);
    assert(memcmp(pkt.payloads[1].data, pay_blob + 2u, 3u) == 0);

    buf[2] ^= 1u;
    assert(open8030_mac_parse(buf, total, &pkt) == -5);

    const size_t n17 = ref_mac_wire_outband_payloads(
        buf, sizeof buf, 0u, 0u, 17u, ob, 0u,
        (const open8030_payload[]){ { 0, 0, 0, NULL } }, NULL);
    const size_t hdr = 8u;
    const size_t need_ob = hdr + ((17u + 3u) & ~3u);
    assert(open8030_mac_parse(buf, need_ob - 1u, &pkt) == -6);
    assert(open8030_mac_parse(buf, need_ob, &pkt) == 0);
    assert(pkt.outband_len == 17u);
    assert(memcmp(pkt.outband, ob, 17u) == 0);
    assert(pkt.payload_count == 0u);
    assert(pkt.wire_len == need_ob);
    assert(open8030_mac_parse(buf, n17, &pkt) == 0);

    memset(buf, 0, sizeof buf);
    buf[0] = OPEN8030_MAC_MAGIC;
    buf[6] = 0u;
    buf[7] = 1u;
    ref_wr_le32(buf + 8, 40u << 12);
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, 12u));
    assert(open8030_mac_parse(buf, 50u, &pkt) == -7);
}

static void test_mac_outband_padding_and_zero_len_payload(void) {
    uint8_t buf[128];
    open8030_mac_packet pkt;

    static const uint8_t ob1[1] = { 0xaau };
    const open8030_payload d0 = { 0u, 0u, 0u, NULL };
    const size_t n0 = ref_mac_wire_outband_payloads(
        buf, sizeof buf, 1u, 0u, 1u, ob1, 1u, &d0, NULL);
    assert(open8030_mac_parse(buf, n0, &pkt) == 0);
    assert(pkt.wire_len == n0);
    assert(pkt.payloads[0].length == 0u && pkt.payloads[0].data == NULL);

    open8030_payload descs[OPEN8030_MAX_DESCRIPTORS];
    for (uint8_t i = 0; i < OPEN8030_MAX_DESCRIPTORS; i++) {
        descs[i].port = i;
        descs[i].flags = 0u;
        descs[i].length = 0u;
        descs[i].data = NULL;
    }
    const size_t n16 = ref_mac_wire_outband_payloads(
        buf, sizeof buf, 0xfeu, 0u, 0u, NULL, OPEN8030_MAX_DESCRIPTORS, descs, NULL);
    assert(open8030_mac_parse(buf, n16, &pkt) == 0);
    assert(pkt.payload_count == OPEN8030_MAX_DESCRIPTORS && pkt.wire_len == n16);
}

static void test_mac_seq_opaque_bytes_passthrough(void) {
    static const struct {
        uint8_t seq;
        uint8_t opaque;
    } k_rows[] = {
        { 0u, 255u },
        { 1u, 254u },
        { 127u, 128u },
        { 254u, 1u },
        { 255u, 0u },
    };
    uint8_t buf[64];
    open8030_mac_packet pkt;
    for (size_t i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++) {
        static const uint8_t ob[8];
        const open8030_payload none = { 0, 0, 0, NULL };
        const size_t n = ref_mac_wire_outband_payloads(
            buf, sizeof buf, k_rows[i].seq, k_rows[i].opaque, 8u, ob, 0u, &none, NULL);
        assert(open8030_mac_parse(buf, n, &pkt) == 0);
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

static void test_encode_dev_inner_report_crc_and_bit_packing(void) {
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

    const uint8_t *const rep_wire = buf + 8u;
    assert(ref_rd_le16(rep_wire + 2) == ref_crc16_zero_bytes_2_3(rep_wire, 16u));
    assert(rep_wire[0] == 16u);
    assert(rep_wire[1] == 0u);
    assert(rep_wire[4] == 0x4eu); /* state=2, slot=3, pairing bit set */
    assert(rep_wire[5] == 17u);
    assert(rep_wire[6] == 0xe9u); /* status high bits + slot_value */
    assert(memcmp(rep_wire + 8u, rep.local_id, 4u) == 0);

    open8030_mac_packet pkt;
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(pkt.seq == 9u);
    assert(pkt.outband_len == 16u);

    open8030_dev_report inactive = {
        .state = 0,
        .slot = 3,
        .pairing = 1,
        .rx_channel = 9,
        .slot_value = 63,
        .status_bits = 0xff,
        .local_id = { 0x55, 0x44, 0x33, 0x22 },
    };
    const int n2 = open8030_encode_dev_packet(10u, &inactive, 0, NULL, 0, buf, sizeof buf);
    assert(n2 == 24);
    const uint8_t *const rep2 = buf + 8u;
    assert(rep2[4] == 0x60u); /* state=0 forces slot=8, pairing bit preserved */
    assert(rep2[5] == 9u);
    assert(rep2[6] == 0xc0u); /* status masked to top bits, slot_value suppressed */
    assert(open8030_mac_parse(buf, (size_t)n2, &pkt) == 0);
    assert(pkt.seq == 10u);
}

static void test_encode_dev_sequence_wrap_through_encoder(void) {
    open8030_dev_report rep = {
        .state = 1,
        .slot = OPEN8030_SLOT_UNASSIGNED,
        .rx_channel = 2,
        .status_bits = 0x40,
        .local_id = { 1, 2, 3, 4 },
    };
    uint8_t buf[32];
    open8030_mac_packet pkt;

    for (unsigned i = 0; i < 2u; i++) {
        const uint8_t seq = (i == 0u) ? 255u : 0u;
        const int n = open8030_encode_dev_packet(seq, &rep, 0, NULL, 0, buf, sizeof buf);
        assert(n == 24);
        assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
        assert(pkt.seq == seq);
    }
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
    test_mac_parse_null_and_short();
    test_mac_parse_bad_magic_and_reserved();
    test_mac_parse_descriptor_count_and_header_len();
    test_mac_documented_descriptor();
    test_mac_independent_wire_builder_roundtrip();
    test_mac_parse_crc_outband_payload_errors();
    test_mac_outband_padding_and_zero_len_payload();
    test_mac_seq_opaque_bytes_passthrough();
    test_encode_dev_errors_and_bounds();
    test_encode_dev_inner_report_crc_and_bit_packing();
    test_encode_dev_sequence_wrap_through_encoder();
    test_encode_dev_max_payload_roundtrip();
    test_encode_dev_offline_uplink_vector();
    printf("open8030_mac_wire_host_test: all tests passed\n");
    return 0;
}
