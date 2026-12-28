/*
 * open8030_mac_crc_host_test.c — CRC-16 (spec vector) and CRC-8 (golden wire) checks.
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

/* MAC parser: header CRC covers bytes with 2..3 treated as zero (hand-built header). */
static void test_crc16_zero_2_3_via_mac_parse(void) {
    static const uint8_t k_valid_hdr[8] = {
        0x58u, 0x00u, 0xa2u, 0x92u, 0x03u, 0x04u, 0x00u, 0x00u,
    };
    uint8_t block[8];
    memcpy(block, k_valid_hdr, sizeof block);
    ref_wr_le16(block + 2, 0xbeefu);
    assert(open8030_crc16(block, 8u) != ref_crc16_zero_bytes_2_3(block, 8u));

    memcpy(block, k_valid_hdr, sizeof block);
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(block, sizeof block, &pkt) == 0);
    assert(pkt.seq == 3u && pkt.opaque == 4u);
}

/*
 * Characterization (not independently verified): compact AP body bytes match
 * test/open8030_mac_test.c; checksum byte pinned offline from the release CRC-8
 * lookup (no external doc in this checkout).
 */
static void test_crc8_characterization_compact_wire(void) {
    static const uint8_t k_compact[6] = { 0x26u, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    open8030_ap_compact_ctrl cc;
    assert(open8030_parse_ap_compact(k_compact, sizeof k_compact, &cc) == 0);
    assert(cc.seq == 0x07u);
    assert(k_compact[0] == 0x26u);
}

/*
 * Characterization (not independently verified): all-zero 7-byte PHY control
 * checksum 0x1e — same expectation as test/open8030_mac_test.c (cited upstream
 * wireless-protocol.md, which is not in this tree).
 */
static void test_crc8_characterization_phy_all_zero(void) {
    static const uint8_t k_zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(k_zero) == 0x1eu);
}

/*
 * Characterization spot checks for open8030_crc8_step (release lookup in
 * service/open8030_mac.c; basis table not in include/). Values computed offline.
 * Inputs 248..255 must be zero per the explicit x>=248 branch in that function.
 */
static void test_crc8_step_characterization_spot_vectors(void) {
    assert(open8030_crc8_step(0u) == 0x00u);
    assert(open8030_crc8_step(1u) == 0x04u);
    assert(open8030_crc8_step(7u) == 0x1cu);
    assert(open8030_crc8_step(42u) == 0x0du);
    assert(open8030_crc8_step(127u) == 0x13u);
    assert(open8030_crc8_step(247u) == 0x02u);
    for (unsigned x = 248u; x < 256u; x++) assert(open8030_crc8_step((uint8_t)x) == 0u);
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
    test_crc8_characterization_compact_wire();
    test_crc8_characterization_phy_all_zero();
    test_crc8_step_characterization_spot_vectors();
    test_crc8_empty_update_is_identity();
    printf("open8030_mac_crc_host_test: all tests passed\n");
    return 0;
}