/*
 * ar8030_osd_scan_test.c — FE A5 stream scan: unknown types, adjacent messages, type-2 length field.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_osd.h"
#include "ar8030_osd_util.h"

static void test_unknown_type_advance(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t buf[24];
    memset(buf, 0, sizeof buf);
    test_fe_a5_hdr(buf, 1u, 10u, 99u);
    buf[7] = 0xaa;
    assert(ar8030_osd_push(&p, buf, sizeof buf) == 0);
    test_fe_a5_hdr(buf + 2, 2u, 16u, 4u);
    buf[2 + 21] = 0;
    assert(ar8030_osd_push(&p, buf, 2u + 7u + 16u) == 0);
    assert(p.air.versions == 1u);
}

static void test_type2_len_zero_skip(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t b[16];
    test_fe_a5_hdr(b, 0u, 0u, 2u);
    assert(ar8030_osd_push(&p, b, 12u) == 0);
    assert(p.msp_len == 0u);
}

static void test_type2_msp_boundary(void) {
    ar8030_osd_parser p;
    uint8_t dp[16];
    dp[0] = 0x35u;
    dp[1] = 0u;
    dp[2] = 0u;
    size_t dpn = 3u;
    dp[dpn++] = 5u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dp[dpn++] = 'x';
    uint8_t msp[48], tel[64];
    const size_t tl = test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, dpn));
    ar8030_osd_init(&p);
    assert(ar8030_osd_push(&p, tel, tl - 2u) == 0 && p.screen.count == 0u);
    assert(p.msp_len > 0u);
    ar8030_osd_init(&p);
    assert(ar8030_osd_push(&p, tel, tl - 1u) == 1);
}

int main(void) {
    test_unknown_type_advance();
    test_type2_len_zero_skip();
    test_type2_msp_boundary();
    printf("ar8030_osd_scan_test: OK\n");
    return 0;
}
