/*
 * open8030_mac_wire_host_test.c — 0x58 MAC parse/encode, sequences, padding, errors.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* Characterization spot-checks (fpvOS ground channel list; full table not in include/). */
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

static void test_mac_parse_descriptor_count_and_header_len(void) {
    uint8_t b[128];
    open8030_mac_packet pkt;

    memset(b, 0, sizeof b);
    b[0] = OPEN8030_MAC_MAGIC;
    b[7] = OPEN8030_MAX_DESCRIPTORS + 1u;
    assert(open8030_mac_parse(b, sizeof b, &pkt) == -3);

    b[7] = 4u;
    ref_wr_le16(b + 2, ref_crc16_zero_bytes_2_3(b, 24u));
    assert(open8030_mac_parse(b, 23u, &pkt) == -4);
    assert(open8030_mac_parse(b, 11u, &pkt) == -4); /* 8 < len < hdr_len */
}

static void test_mac_parse_crc_outband_payload_errors(void) {
    const uint8_t p0[] = { 0xde, 0xad };
    const uint8_t p1[] = { 0xbe, 0xef, 0x00 };
    const uint8_t *pl[] = { p0, p1 };
    const uint32_t lens[] = { 2u, 3u };
    const uint8_t ports[] = { 1u, 2u };
    const uint8_t flags[] = { 5u, 9u };
    uint8_t ob[16];
    memset(ob, 0xcc, sizeof ob);
    uint8_t buf[96];

    const size_t n = ref_build_mac(buf, sizeof buf, 0xa5u, 0x11u, ob, 16u, pl, lens, ports, flags, 2u);
    assert(n == 8u + 8u + 16u + 5u);
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(buf, n, &pkt) == 0);
    assert(pkt.seq == 0xa5u && pkt.opaque == 0x11u);
    assert(pkt.outband_len == 16u && pkt.outband == buf + 16u);
    assert(pkt.payload_count == 2u);
    assert(pkt.payloads[0].port == 1u && pkt.payloads[0].flags == 5u && pkt.payloads[0].length == 2u);
    assert(pkt.payloads[1].port == 2u && pkt.payloads[1].flags == 9u && pkt.payloads[1].length == 3u);
    assert(pkt.wire_len == n);
    assert(memcmp(pkt.payloads[0].data, p0, 2) == 0);
    assert(memcmp(pkt.payloads[1].data, p1, 3) == 0);

    buf[2] ^= 1u;
    assert(open8030_mac_parse(buf, n, &pkt) == -5);
    buf[2] ^= 1u;

    /* outband_len 17 -> 20 B padded; supply len one byte short of aligned outband */
    buf[6] = 17u;
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, 8u + 8u));
    const size_t hdr = 8u + 8u;
    const size_t need_ob = hdr + 20u;
    assert(open8030_mac_parse(buf, need_ob - 1u, &pkt) == -6);

    uint8_t payload_40[40];
    memset(payload_40, 0xa5, sizeof payload_40);
    memset(buf, 0, sizeof buf);
    const uint32_t plen_big[] = { 40u };
    const uint8_t *pe[] = { payload_40 };
    const size_t built = ref_build_mac(buf, sizeof buf, 0, 0, ob, 0u, pe, plen_big, ports, flags, 1u);
    assert(built == 12u + 40u);
    assert(open8030_mac_parse(buf, 50u, &pkt) == -7);
}

static void test_mac_outband_padding_and_zero_len_payload(void) {
    uint8_t buf[128];
    open8030_mac_packet pkt;
    const uint8_t *empty_payloads[] = { NULL };
    const uint32_t zero_len[] = { 0u };
    const uint8_t port0[] = { 0u };
    const uint8_t flags0[] = { 0u };

    /* outband_len 1 -> 4 bytes padded region, no bytes required inside */
    size_t n = ref_build_mac(buf, sizeof buf, 1u, 0u, (const uint8_t *)"\xaa", 1u,
                             empty_payloads, zero_len, port0, flags0, 1u);
    assert(n == 8u + 4u + 4u + 0u);
    assert(open8030_mac_parse(buf, n, &pkt) == 0);
    assert(pkt.wire_len == n);
    assert(pkt.payloads[0].length == 0u && pkt.payloads[0].data == NULL);

    /* sixteen payloads, all zero-length */
    const uint8_t *pl16[16];
    uint32_t lens16[16];
    uint8_t ports16[16];
    uint8_t flags16[16];
    for (int i = 0; i < 16; i++) {
        pl16[i] = NULL;
        lens16[i] = 0u;
        ports16[i] = (uint8_t)i;
        flags16[i] = 0u;
    }
    n = ref_build_mac(buf, sizeof buf, 0xfeu, 0u, NULL, 0u, pl16, lens16, ports16, flags16, 16u);
    assert(n == 8u + 64u);
    assert(open8030_mac_parse(buf, n, &pkt) == 0);
    assert(pkt.payload_count == 16u && pkt.wire_len == n);
}

static void test_mac_seq_wrap_and_opaque(void) {
    uint8_t buf[64];
    uint8_t ob[8];
    open8030_mac_packet pkt;
    static const uint8_t k_seqs[] = { 0u, 1u, 127u, 254u, 255u };
    for (size_t si = 0; si < sizeof k_seqs; si++) {
        const uint8_t seq = k_seqs[si];
        /* 8-bit ones'-complement of seq; keep in a local — (255u - seq) in assert()
         * folds to ~seq and trips -Wsign-compare under -Wextra. */
        const uint8_t want_opaque = (uint8_t)((unsigned)0xFFu - (unsigned)seq);
        memset(ob, 0, sizeof ob);
        ob[0] = seq;
        const size_t n = ref_build_mac(buf, sizeof buf, seq, want_opaque,
                                       ob, 8u, NULL, NULL, NULL, NULL, 0u);
        assert(open8030_mac_parse(buf, n, &pkt) == 0);
        assert(pkt.seq == seq);
        assert(pkt.opaque == want_opaque);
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

static void test_encode_dev_report_fields_and_inner_crc(void) {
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
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(pkt.seq == 9u);
    const uint8_t *repb = pkt.outband;
    assert(repb[0] == 16u);
    assert((repb[4] & 0x03u) == 2u);           /* state */
    assert(((repb[4] >> 2) & 0x0fu) == 3u);     /* slot */
    assert((repb[4] & 0x40u) != 0u);             /* pairing */
    assert(repb[5] == 17u);                      /* rx_channel */
    assert((repb[6] & 0xc0u) == 0xc0u);          /* status_bits top */
    assert((repb[6] & 0x3fu) == 41u);            /* slot_value */
    assert(memcmp(repb + 8, rep.local_id, 4) == 0);
    assert(ref_crc16_zero_bytes_2_3(repb, 16u) == ref_rd_le16(repb + 2));

    buf[8u + 14u] ^= 1u; /* corrupt inner DEV report payload; MAC envelope still valid */
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(ref_crc16_zero_bytes_2_3(pkt.outband, 16u) != ref_rd_le16(pkt.outband + 2));

    rep.state = 0;
    assert(open8030_encode_dev_packet(0, &rep, 0, NULL, 0, buf, sizeof buf) > 0);
    assert(open8030_mac_parse(buf, (size_t)n, &pkt) == 0);
    assert(((pkt.outband[4] >> 2) & 0x0fu) == OPEN8030_SLOT_UNASSIGNED);
    assert((pkt.outband[6] & 0x3fu) == 0u); /* slot_value suppressed */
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
    test_mac_parse_crc_outband_payload_errors();
    test_mac_outband_padding_and_zero_len_payload();
    test_mac_seq_wrap_and_opaque();
    test_encode_dev_errors_and_bounds();
    test_encode_dev_report_fields_and_inner_crc();
    test_encode_dev_max_payload_roundtrip();
    test_encode_dev_offline_uplink_vector();
    printf("open8030_mac_wire_host_test: all tests passed\n");
    return 0;
}