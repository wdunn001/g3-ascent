/*
 * open8030_mac_crc_host_test.c — CRC-16 and CRC-8 reference cross-checks.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "open8030_mac_test_common.h"

#include <stdio.h>

/* Annex B style probe: CRC-16 over "123456789" is 0x31C3 (XMODEM). */
static void test_crc16_annex_vector(void) {
    static const char k_123456789[] = "123456789";
    const uint16_t want = 0x31c3u;
    assert(ref_crc16((const uint8_t *)k_123456789, sizeof k_123456789 - 1u) == want);
    assert(open8030_crc16((const uint8_t *)k_123456789, sizeof k_123456789 - 1u) == want);
}

static void test_crc16_zero_2_3_differs_when_crc_bytes_nonempty(void) {
    uint8_t block[16];
    memset(block, 0xab, sizeof block);
    block[0] = OPEN8030_MAC_MAGIC;
    block[1] = 0u;
    block[7] = 1u;
    ref_wr_le32(block + 8, 4u << 12);

    const uint16_t full = open8030_crc16(block, 16u);
    const uint16_t z23 = ref_crc16_zero_bytes_2_3(block, 16u);
    assert(full != z23); /* bytes 2..3 must not participate as stored */
    ref_wr_le16(block + 2, z23);
    assert(ref_crc16_zero_bytes_2_3(block, 16u) == ref_rd_le16(block + 2));
}

static void test_crc16_matches_reference_randomized(void) {
    uint8_t buf[256];
    for (unsigned seed = 0; seed < 64u; seed++) {
        for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(seed * 17u + (unsigned)i * 31u);
        for (size_t len = 0; len <= sizeof buf; len += 3u) {
            assert(open8030_crc16(buf, len) == ref_crc16(buf, len));
        }
    }
}

static void test_crc8_step_domain_and_basis(void) {
    assert(open8030_crc8_step(0u) == 0u);
    assert(ref_crc8_step(0u) == 0u);
    for (unsigned x = 0; x < 256u; x++) {
        const uint8_t got = open8030_crc8_step((uint8_t)x);
        const uint8_t want = ref_crc8_step((uint8_t)x);
        assert(got == want);
        if (x >= 248u) assert(got == 0u);
    }
    /* Single-bit inputs map to basis rows (derived from header comment, not implementation). */
    assert(open8030_crc8_step(1u) == 0x04u);
    assert(open8030_crc8_step(2u) == 0x08u);
    assert(open8030_crc8_step(4u) == 0x10u);
    assert(open8030_crc8_step(8u) == 0x20u);
    assert(open8030_crc8_step(16u) == 0x23u);
    assert(open8030_crc8_step(32u) == 0x25u);
    assert(open8030_crc8_step(64u) == 0x29u);
    assert(open8030_crc8_step(128u) == 0x31u);
}

static void test_crc8_update_matches_reference(void) {
    static const uint8_t msg[] = { 0x07, 0xab, 0x06, 0x55, 0x01 };
    assert(open8030_crc8_update(0u, msg, sizeof msg) == ref_crc8_update(0u, msg, sizeof msg));
    uint8_t acc = 0x5au;
    assert(open8030_crc8_update(acc, msg, sizeof msg) == ref_crc8_update(acc, msg, sizeof msg));
}

static void test_crc8_empty_update_is_identity(void) {
    assert(open8030_crc8_update(0x42u, NULL, 0u) == 0x42u);
    const uint8_t dummy = 0;
    assert(open8030_crc8_update(0x42u, &dummy, 0u) == 0x42u);
}

int main(void) {
    test_crc16_annex_vector();
    test_crc16_zero_2_3_differs_when_crc_bytes_nonempty();
    test_crc16_matches_reference_randomized();
    test_crc8_step_domain_and_basis();
    test_crc8_update_matches_reference();
    test_crc8_empty_update_is_identity();
    printf("open8030_mac_crc_host_test: all tests passed\n");
    return 0;
}