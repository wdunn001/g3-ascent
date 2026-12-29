/*
 * open8030_mac_crc_host_test.c — CRC-16 and lookup checksum.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* CRC-16/XMODEM: ASCII "123456789" (9 bytes) -> 0x31C3 (widely published check value). */
static void test_crc16_xmodem_check_vector(void) {
    static const char k_123456789[] = "123456789";
    const uint16_t want = 0x31c3u;
    assert(ref_crc16((const uint8_t *)k_123456789, sizeof k_123456789 - 1u) == want);
    assert(open8030_crc16((const uint8_t *)k_123456789, sizeof k_123456789 - 1u) == want);
}

static void test_crc16_matches_independent_reference_randomized(void) {
    uint8_t buf[256];
    for (unsigned seed = 0; seed < 64u; seed++) {
        for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(seed * 17u + (unsigned)i * 31u);
        for (size_t len = 0; len <= sizeof buf; len += 3u) {
            assert(open8030_crc16(buf, len) == ref_crc16(buf, len));
        }
    }
}

/* MAC parser accepts a header whose CRC matches ref_crc16_zero_bytes_2_3. */
static void test_crc16_zero_2_3_via_mac_parse(void) {
    uint8_t block[8];
    memset(block, 0, sizeof block);
    block[0] = OPEN8030_MAC_MAGIC;
    block[4] = 3u;
    block[5] = 4u;
    ref_wr_le16(block + 2, ref_crc16_zero_bytes_2_3(block, 8u));

    open8030_mac_packet pkt;
    assert(open8030_mac_parse(block, sizeof block, &pkt) == 0);
    assert(pkt.seq == 3u && pkt.opaque == 4u);
}

static void test_crc8_step_matches_document(void) {
    for (unsigned x = 0u; x < 256u; x++) assert(open8030_crc8_step((uint8_t)x) == k_doc_crc8[x]);
}

static void test_crc8_update_carries_the_accumulator(void) {
    uint8_t buf[40];
    for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(i * 73u + 5u);
    for (size_t cut = 0; cut <= sizeof buf; cut++) {
        const uint8_t acc = open8030_crc8_update(0u, buf, cut);
        assert(acc == ref_crc8(0u, buf, cut));
        assert(open8030_crc8_update(acc, buf + cut, sizeof buf - cut) == ref_crc8(0u, buf, sizeof buf));
    }
}

/* Bytes 1 to 6, byte 6 with 0xf0 set; the document gives 0x1e for an all-zero message. */
static void test_phy_ctrl_check(void) {
    static const uint8_t k_zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(k_zero) == 0x1eu);

    /* 0x0e: worked out by a script from the document's rule. Without the 0xf0 it would be 0x10. */
    uint8_t msg[7] = { 0u, 0x21u, 0x03u, 0x11u, 0x22u, 0x33u, 0x04u };
    assert(open8030_phy_ctrl_check(msg) == 0x0eu);
    msg[0] = 0xffu; /* the check itself is not part of it */
    msg[6] = 0xf4u;
    assert(open8030_phy_ctrl_check(msg) == 0x0eu);
}

static void test_crc8_empty_update_is_identity(void) {
    assert(open8030_crc8_update(0x42u, NULL, 0u) == 0x42u);
    const uint8_t dummy = 0;
    assert(open8030_crc8_update(0x42u, &dummy, 0u) == 0x42u);
}

int main(void) {
    test_crc16_xmodem_check_vector();
    test_crc16_matches_independent_reference_randomized();
    test_crc16_zero_2_3_via_mac_parse();
    test_crc8_step_matches_document();
    test_crc8_update_carries_the_accumulator();
    test_phy_ctrl_check();
    test_crc8_empty_update_is_identity();
    printf("open8030_mac_crc_host_test: all tests passed\n");
    return 0;
}
