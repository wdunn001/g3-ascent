/*
 * open8030_dev_ap_ext_test.c — AP extension TLV parser, beacon-tail detector, peer ACL.
 * The header gives "4-byte LE bitmap + TLVs" and a 6-bit bitmap. The order of the fields, their
 * length and count bytes, the ext3 trimming and the error codes are pins of what the parser does.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "open8030_dev.h"
#include "open8030_dev_test_util.h"

static void test_parse_ap_ext_null_and_short(void) {
    open8030_ap_ext ext;
    assert(open8030_parse_ap_ext(NULL, 8u, 0u, &ext) == -1);
    uint8_t buf[8] = { 0 };
    assert(open8030_parse_ap_ext(buf, 3u, 0u, &ext) == -1);
    assert(open8030_parse_ap_ext(buf, 4u, 0u, NULL) == -1);
}

static void test_parse_ap_ext_bitmap_reserved(void) {
    uint8_t buf[16];
    open8030_ap_ext ext;
    o8030_wr_le32(buf, 0x00000040u); /* bit above lower 6 -> reject */
    assert(open8030_parse_ap_ext(buf, sizeof buf, 0x1234u, &ext) == -2); /* pinned parser code */
    o8030_wr_le32(buf, 0xffffffc0u);
    assert(open8030_parse_ap_ext(buf, sizeof buf, 0u, &ext) == -2);
}

static void test_parse_ap_ext_empty_bitmap(void) {
    uint8_t buf[8];
    open8030_ap_ext ext;
    memset(&ext, 0xff, sizeof ext);
    size_t n = o8030_ap_ext_bytes(0u, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, buf, sizeof buf);
    assert(n == 4u);
    assert(open8030_parse_ap_ext(buf, n, 0xbeefu, &ext) == 0);
    assert(ext.slot0 == 0xbeefu);
    assert(ext.ext_bitmap == 0u);
    assert(ext.allowed_count == 0u);
    assert(ext.ext3_len == 0u);
}

static void test_parse_ap_ext_truncation_each_bit(void) {
    uint8_t buf[64];
    open8030_ap_ext ext;
    for (uint32_t bit = 0x01u; bit <= 0x08u; bit <<= 1) {
        memset(buf, 0, sizeof buf);
        o8030_wr_le32(buf, bit);
        assert(open8030_parse_ap_ext(buf, 4u, 0u, &ext) == -3);
    }
}

static void test_parse_ap_ext_tlv_length_overrun(void) {
    uint8_t buf[32];
    open8030_ap_ext ext;

    memset(buf, 0, sizeof buf);
    o8030_wr_le32(buf, 0x01u);
    buf[4] = 3u;
    assert(open8030_parse_ap_ext(buf, 6u, 0u, &ext) == -3);

    memset(buf, 0, sizeof buf);
    o8030_wr_le32(buf, 0x02u);
    buf[4] = 4u;
    assert(open8030_parse_ap_ext(buf, 7u, 0u, &ext) == -3);

    memset(buf, 0, sizeof buf);
    o8030_wr_le32(buf, 0x04u);
    buf[4] = 2u; /* needs 8 bytes for peers */
    assert(open8030_parse_ap_ext(buf, 10u, 0u, &ext) == -3);

    memset(buf, 0, sizeof buf);
    o8030_wr_le32(buf, 0x08u);
    buf[4] = 5u;
    assert(open8030_parse_ap_ext(buf, 8u, 0u, &ext) == -3);
}

static void test_parse_ap_ext_tlv1_tlv2(void) {
    uint8_t buf[32];
    open8030_ap_ext ext;
    static const uint8_t a[] = { 0xde, 0xad };
    static const uint8_t b[] = { 0xbe, 0xef, 0x00 };
    static const uint8_t peer[4] = { 0xca, 0xfe, 0xba, 0xbe };
    size_t n = o8030_ap_ext_bytes(0x07u, a, sizeof a, b, sizeof b, (const uint8_t(*)[4])&peer, 1u, NULL, 0u,
                                  buf, sizeof buf);
    assert(n == 4u + 1u + 2u + 1u + 3u + 1u + 4u);
    assert(open8030_parse_ap_ext(buf, n, 9u, &ext) == 0);
    assert(ext.slot0 == 9u);
    assert(ext.ext_bitmap == 0x07u);
    assert(ext.allowed_count == 1u);
    assert(memcmp(ext.allowed_peers[0], peer, 4u) == 0);
}

static void test_parse_ap_ext_peers_and_cap(void) {
    uint8_t buf[128];
    open8030_ap_ext ext;
    uint8_t peers[12][4];
    for (int i = 0; i < 12; i++) {
        peers[i][0] = (uint8_t)i;
        peers[i][1] = 0xaau;
        peers[i][2] = 0x55u;
        peers[i][3] = (uint8_t)(0xff - i);
    }
    size_t n = o8030_ap_ext_bytes(0x04u, NULL, 0u, NULL, 0u, peers, 12u, NULL, 0u, buf, sizeof buf);
    assert(n == 4u + 1u + 12u * 4u);
    assert(open8030_parse_ap_ext(buf, n, 0u, &ext) == 0);
    assert(ext.allowed_count == OPEN8030_DEV_MAX_PEERS);
    assert(memcmp(ext.allowed_peers[0], peers[0], 4u) == 0);
    assert(memcmp(ext.allowed_peers[7], peers[7], 4u) == 0);
    /* Parser keeps only the first OPEN8030_DEV_MAX_PEERS wire entries. */
    assert(open8030_ap_ext_allows_peer(&ext, peers[7]));
    assert(!open8030_ap_ext_allows_peer(&ext, peers[8]));
}

static void test_parse_ap_ext_ext3_trim(void) {
    uint8_t buf[64];
    uint8_t blob[20];
    memset(blob, 0x5au, sizeof blob);
    open8030_ap_ext ext;
    size_t n = o8030_ap_ext_bytes(0x08u, NULL, 0u, NULL, 0u, NULL, 0u, blob, 20u, buf, sizeof buf);
    assert(open8030_parse_ap_ext(buf, n, 0u, &ext) == 0);
    assert(ext.ext3_len == sizeof ext.ext3);
    assert(memcmp(ext.ext3, blob, ext.ext3_len) == 0);
}

static void test_parse_ap_ext_unparsed_high_bits_in_six(void) {
    /* Bits 0x10/0x20 set but no TLVs defined: parser accepts (bitmap mask 0x3f). */
    uint8_t buf[8];
    open8030_ap_ext ext;
    o8030_wr_le32(buf, 0x00000030u);
    assert(open8030_parse_ap_ext(buf, sizeof buf, 0u, &ext) == 0);
    assert(ext.ext_bitmap == 0x30u);
}

static void test_ap_ext_allows_peer_edges(void) {
    open8030_ap_ext ext;
    memset(&ext, 0, sizeof ext);
    const uint8_t id[4] = { 1, 2, 3, 4 };
    assert(!open8030_ap_ext_allows_peer(NULL, id));
    assert(!open8030_ap_ext_allows_peer(&ext, NULL));
    assert(!open8030_ap_ext_allows_peer(&ext, id));
    memcpy(ext.allowed_peers[0], id, 4u);
    ext.allowed_count = 1u;
    assert(open8030_ap_ext_allows_peer(&ext, id));
}

static void test_is_beacon_tail(void) {
    uint8_t tail[32];
    memset(tail, 0, sizeof tail);
    tail[0] = 0x34u;
    tail[1] = 0x12u;
    uint8_t peers[1][4] = { { 0x11, 0x22, 0x33, 0x44 } };
    size_t ext_n = o8030_ap_ext_bytes(0x0cu, NULL, 0u, NULL, 0u, peers, 1u, (const uint8_t[]){ 0x50u }, 1u,
                                      tail + 16u, sizeof tail - 16u);
    assert(ext_n >= 4u);
    assert(open8030_is_beacon_tail(NULL, 32u) == 0);
    assert(open8030_is_beacon_tail(tail, 20u) == 0);
    assert(open8030_is_beacon_tail(tail, 16u + ext_n - 1u) == 0);
    assert(open8030_is_beacon_tail(tail, 16u + ext_n) != 0);
    /* Truncate peer list mid-TLV */
    assert(open8030_is_beacon_tail(tail, 16u + 4u + 1u) == 0);
    /* Zero bitmap is not an idle beacon */
    memset(tail + 16u, 0, 16u);
    assert(open8030_is_beacon_tail(tail, sizeof tail) == 0);
}

int main(void) {
    test_parse_ap_ext_null_and_short();
    test_parse_ap_ext_bitmap_reserved();
    test_parse_ap_ext_empty_bitmap();
    test_parse_ap_ext_truncation_each_bit();
    test_parse_ap_ext_tlv_length_overrun();
    test_parse_ap_ext_tlv1_tlv2();
    test_parse_ap_ext_peers_and_cap();
    test_parse_ap_ext_ext3_trim();
    test_parse_ap_ext_unparsed_high_bits_in_six();
    test_ap_ext_allows_peer_edges();
    test_is_beacon_tail();
    printf("open8030_dev_ap_ext_test: parser, ACL, beacon-tail OK\n");
    return 0;
}