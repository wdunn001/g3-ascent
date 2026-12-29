/*
 * ar8030_osd_scan_test.c — FE A5 stream scan: unknown types, adjacent messages, an empty type 2.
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
    uint8_t buf[32];
    memset(buf, 0, sizeof buf);
    test_fe_a5_hdr(buf, 1u, 10u, 99u);
    buf[7] = 0xaa;
    assert(ar8030_osd_push(&p, buf, sizeof buf) == 0);
    test_fe_a5_hdr(buf + 2, 2u, 16u, 4u);
    buf[2 + 21] = 0;
    assert(ar8030_osd_push(&p, buf, 2u + 7u + 16u) == 0);
    assert(p.air.versions == 1u);
}

/* What follows a message of an unknown type in the same push still counts. */
static void test_unknown_type_then_known(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t buf[17 + 23];
    memset(buf, 0, sizeof buf);
    test_fe_a5_hdr(buf, 1u, 10u, 99u);
    test_fe_a5_hdr(buf + 17, 2u, 16u, 4u);
    buf[17 + 21] = 1u;
    assert(ar8030_osd_push(&p, buf, sizeof buf) == 0);
    assert(p.air.versions == 1u && p.air.low_setting == 1);
}

static void test_type2_len_zero_skip(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t b[16];
    test_fe_a5_hdr(b, 0u, 0u, 2u);
    assert(ar8030_osd_push(&p, b, 12u) == 0);
    assert(p.msp_len == 0u);
}

int main(void) {
    test_unknown_type_advance();
    test_unknown_type_then_known();
    test_type2_len_zero_skip();
    printf("ar8030_osd_scan_test: OK\n");
    return 0;
}
