/*
 * open8030_mac_crc_host_test.c — CRC-16 checks plus fixed CRC-8 characterization vectors.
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

/*
 * All-zero 7-byte PHY control checksum 0x1e — same expectation as
 * test/open8030_mac_test.c (cited upstream wireless-protocol.md).
 */
static void test_crc8_phy_all_zero_documented_vector(void) {
    static const uint8_t k_zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(k_zero) == 0x1eu);
}

static void test_crc8_compact_roundtrip_and_bad_checksum(void) {
    /* Characterization vector: compact AP control bytes with fixed checksum. */
    uint8_t compact[6] = { 0x26u, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };

    open8030_ap_compact_ctrl cc;
    assert(open8030_parse_ap_compact(compact, sizeof compact, &cc) == 0);
    assert(cc.seq == 0x07u && cc.token == 0xabu);

    compact[0] ^= 1u;
    assert(open8030_parse_ap_compact(compact, sizeof compact, &cc) == -2);
}

static void test_crc8_step_characterization_vectors(void) {
    static const struct {
        uint8_t x;
        uint8_t want;
    } k_rows[] = {
        { 0x01u, 0x04u }, { 0x02u, 0x08u }, { 0x04u, 0x10u }, { 0x08u, 0x20u },
        { 0x10u, 0x23u }, { 0x20u, 0x25u }, { 0x40u, 0x29u }, { 0x80u, 0x31u },
        { 0xf7u, 0x02u }, { 0xf8u, 0x00u }, { 0xffu, 0x00u },
    };
    for (size_t i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++) {
        assert(open8030_crc8_step(k_rows[i].x) == k_rows[i].want);
    }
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
    test_crc8_phy_all_zero_documented_vector();
    test_crc8_compact_roundtrip_and_bad_checksum();
    test_crc8_step_characterization_vectors();
    test_crc8_empty_update_is_identity();
    printf("open8030_mac_crc_host_test: all tests passed\n");
    return 0;
}