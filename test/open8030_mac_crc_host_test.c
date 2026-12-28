/*
 * open8030_mac_crc_host_test.c — CRC-16 (spec vector) and CRC-8 (golden wire) checks.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* CRC-16/XMODEM check vector (ISO 3309 / classic "123456789" -> 0x31C3). */
static void test_crc16_annex_vector(void) {
    static const char k_123456789[] = "123456789";
    const uint16_t want = 0x31c3u;
    assert(ref_crc16((const uint8_t *)k_123456789, sizeof k_123456789 - 1u) == want);
    assert(open8030_crc16((const uint8_t *)k_123456789, sizeof k_123456789 - 1u) == want);
}

static void test_crc16_matches_table_reference_randomized(void) {
    uint8_t buf[256];
    for (unsigned seed = 0; seed < 64u; seed++) {
        for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(seed * 17u + (unsigned)i * 31u);
        for (size_t len = 0; len <= sizeof buf; len += 3u) {
            assert(open8030_crc16(buf, len) == ref_crc16(buf, len));
        }
    }
}

/* Parser accepts header CRC only when bytes 2..3 are masked to zero in the CRC input. */
static void test_crc16_zero_2_3_via_mac_parse(void) {
    uint8_t block[24];
    memset(block, 0, sizeof block);
    block[0] = OPEN8030_MAC_MAGIC;
    block[7] = 0u;
    ref_wr_le16(block + 2, 0xbeefu); /* nonzero stored CRC field */
    block[4] = 3u;
    block[5] = 4u;
    assert(open8030_crc16(block, 8u) != ref_crc16_zero_bytes_2_3(block, 8u));

    const uint16_t masked = ref_crc16_zero_bytes_2_3(block, 8u);
    ref_wr_le16(block + 2, masked);
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(block, 8u, &pkt) == 0);
    assert(pkt.seq == 3u && pkt.opaque == 4u);
}

/* gehee/Open8030 wireless-protocol.md AP compact example (checksum byte golden). */
static void test_crc8_golden_compact_wire_example(void) {
    uint8_t compact[6] = { 0x26u, 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    open8030_ap_compact_ctrl cc;
    assert(open8030_parse_ap_compact(compact, sizeof compact, &cc) == 0);
    assert(cc.seq == 0x07u);
    assert(open8030_crc8_update(0u, compact + 1, 5u) == 0x26u);
}

/* gehee/Open8030 wireless-protocol.md PHY control all-zero -> 0x1e. */
static void test_crc8_golden_phy_all_zero(void) {
    uint8_t zero[7] = { 0 };
    assert(open8030_phy_ctrl_check(zero) == 0x1eu);
}

/* Characterization: lookup step domain boundary pinned from release behaviour. */
static void test_crc8_step_high_input_zero(void) {
    for (unsigned x = 248u; x < 256u; x++) assert(open8030_crc8_step((uint8_t)x) == 0u);
}

static void test_crc8_update_matches_chained_step(void) {
    static const uint8_t msg[] = { 0x07u, 0xabu, 0x06u, 0x55u, 0x01u };
    uint8_t chained = 0x5au;
    for (size_t i = 0; i < sizeof msg; i++)
        chained = open8030_crc8_step((uint8_t)(chained ^ msg[i]));
    assert(open8030_crc8_update(0x5au, msg, sizeof msg) == chained);
}

static void test_crc8_empty_update_is_identity(void) {
    assert(open8030_crc8_update(0x42u, NULL, 0u) == 0x42u);
    const uint8_t dummy = 0;
    assert(open8030_crc8_update(0x42u, &dummy, 0u) == 0x42u);
}

int main(void) {
    test_crc16_annex_vector();
    test_crc16_matches_table_reference_randomized();
    test_crc16_zero_2_3_via_mac_parse();
    test_crc8_golden_compact_wire_example();
    test_crc8_golden_phy_all_zero();
    test_crc8_step_high_input_zero();
    test_crc8_update_matches_chained_step();
    test_crc8_empty_update_is_identity();
    printf("open8030_mac_crc_host_test: all tests passed\n");
    return 0;
}