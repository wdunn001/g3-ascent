/*
 * ar8030_osd_msp_test.c — type 2 MSP v2 cmd 182, 53x20 DisplayPort screens, truncation.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_osd.h"
#include "ar8030_osd_util.h"

static size_t dp_segment(uint8_t *dp, size_t at, uint8_t row, uint8_t col, uint8_t attr, const char *txt, size_t n) {
    const size_t total = 4u + n;
    dp[at++] = (uint8_t)total;
    dp[at++] = row;
    dp[at++] = col;
    dp[at++] = attr;
    memcpy(dp + at, txt, n);
    return at + n;
}

static void test_msp_minimal_screen(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[32];
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dpn = dp_segment(dp, dpn, 2u, 5u, 0x03u, "FPV", 3u);
    uint8_t msp[64], tel[96];
    const size_t ml = test_msp_osd_pack(msp, dp, dpn);
    const size_t tl = test_tel_type2(tel, msp, ml);
    assert(ar8030_osd_push(&p, tel, tl) == 1);
    assert(p.screen.count == 1u);
    assert(p.screen.cell[2][5] == 'F' && p.screen.attr[2][5] == 0x03u);
    assert(p.screen.cell[0][0] == 0u);
}

static void test_msp_full_row_and_clear(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[128];
    char rowtxt[53];
    memset(rowtxt, 'A', 53);
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dpn = dp_segment(dp, dpn, 0u, 0u, 1u, rowtxt, 53u);
    uint8_t msp[256], tel[320];
    const size_t tl = test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, dpn));
    assert(ar8030_osd_push(&p, tel, tl) == 1);
    for (int c = 0; c < 53; c++) assert(p.screen.cell[0][c] == 'A' && p.screen.attr[0][c] == 1u);
    dpn = 3u;
    dpn = dp_segment(dp, dpn, 0u, 0u, 2u, "Z", 1u);
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, dpn))) == 1);
    assert(p.screen.cell[0][0] == 'Z' && p.screen.cell[0][1] == 0);
}

static void test_msp_truncation(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[32];
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dpn = dp_segment(dp, dpn, 19u, 50u, 0u, "ABCDE", 5u); /* cols 50-52 only */
    uint8_t msp[64], tel[80];
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, dpn))) == 1);
    assert(p.screen.cell[19][50] == 'A' && p.screen.cell[19][52] == 'C');
    assert(p.screen.cell[19][49] == 0u);
    dpn = 3u;
    dpn = dp_segment(dp, dpn, 25u, 0u, 0u, "X", 1u); /* row off grid */
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, dpn))) == 1);
    assert(p.screen.count == 2u);
}

static void test_msp_long_multisegment(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[512];
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    for (int r = 0; r < AR8030_OSD_ROWS; r++) {
        char ch[1];
        ch[0] = (char)('0' + r % 10);
        dpn = dp_segment(dp, dpn, (uint8_t)r, 0u, (uint8_t)(r & 3), ch, 1u);
        ch[0] = (char)('a' + r % 26);
        dpn = dp_segment(dp, dpn, (uint8_t)r, (uint8_t)(AR8030_OSD_COLS - 1), (uint8_t)(r & 3), ch, 1u);
    }
    uint8_t msp[600], tel[650];
    const size_t ml = test_msp_osd_pack(msp, dp, dpn);
    assert(ml < sizeof msp);
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, ml)) == 1);
    for (int r = 0; r < AR8030_OSD_ROWS; r++) {
        assert(p.screen.cell[r][0] == (uint8_t)('0' + r % 10));
        assert(p.screen.cell[r][AR8030_OSD_COLS - 1] == (uint8_t)('a' + r % 26));
    }
}

static void test_msp_bad_dp_and_chunks(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[24];
    memcpy(dp, "\x34\x00\x00", 3u); /* not 0x35 */
    uint8_t msp[64], tel[80];
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, 3u))) == 0);
    assert(p.screen.count == 0u);
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dp[dpn++] = 2u; /* total < 4: malformed chunk */
    dp[dpn++] = 0u;
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, dpn))) == 1);
    assert(p.screen.count == 1u && p.screen.cell[0][0] == 0u);
}

static void test_msp_crc_func_reject(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[16];
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dpn = dp_segment(dp, dpn, 1u, 1u, 0u, "?", 1u);
    uint8_t msp[64], tel[80];
    const size_t ml = test_msp_osd_pack(msp, dp, dpn);
    msp[4] = 181u; /* wrong command */
    msp[ml - 1u] = test_msp_crc8(msp + 3u, ml - 4u);
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, ml)) == 0);
    msp[4] = 182u;
    msp[ml - 1u] ^= 0x55u;
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, ml)) == 0);
}

static void test_msp_oversize_and_resync(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t msp[32] = { 0 };
    size_t mp = 0u;
    msp[mp++] = '$';
    msp[mp++] = 'X';
    msp[mp++] = '>';
    msp[mp++] = 0u;
    msp[mp++] = 182u;
    msp[mp++] = 0u;
    msp[mp++] = 0xffu;
    msp[mp++] = 0x21u; /* size > AR8030_MSP_MAX_SIZE */
    uint8_t tel[64];
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, mp + 1u)) == 0);
    assert(p.msp_len == 0u);
}

static void test_msp_direction_in(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[16];
    size_t dpn = 0u;
    dp[dpn++] = 0x35u;
    dp[dpn++] = 0u;
    dp[dpn++] = 0u;
    dpn = dp_segment(dp, dpn, 0u, 0u, 0u, "!", 1u);
    uint8_t msp[48], tel[64];
    const size_t ml = test_msp_osd_pack(msp, dp, dpn);
    msp[2] = '<';
    msp[ml - 1u] = test_msp_crc8(msp + 3u, ml - 4u);
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, ml)) == 1);
    assert(p.screen.cell[0][0] == '!');
}

/* A type-2 message that goes on in the next packet: its piece of the screen is not lost, and its trailing bytes do not get into
 * the screen's. One behind it in the same push still counts. */
static void test_type2_split(void) {
    uint8_t dp[64], msp[96], tel[2][96], wire[192];
    size_t d = 0u;
    dp[d++] = 0x35u;
    dp[d++] = 0u;
    dp[d++] = 0u;
    d = dp_segment(dp, d, 3u, 4u, 0u, "SPLIT ACROSS PACKETS", 20u);
    const size_t ml = test_msp_osd_pack(msp, dp, d), half = ml / 2u;
    const size_t t0 = test_tel_type2(tel[0], msp, half), t1 = test_tel_type2(tel[1], msp + half, ml - half);
    memcpy(wire, tel[0], t0);
    memcpy(wire + t0, tel[1], t1);
    for (size_t cut = 11u; cut < t0 + t1; cut++) {
        if (cut > t0 && cut < t0 + 11u) continue; /* a header cut this early is still lost */
        ar8030_osd_parser p;
        ar8030_osd_init(&p);
        int fresh = ar8030_osd_push(&p, wire, cut);
        fresh |= ar8030_osd_push(&p, wire + cut, t0 + t1 - cut);
        assert(fresh == 1 && p.screen.count == 1u);
        assert(p.screen.cell[3][4] == 'S' && p.screen.cell[3][23] == 'S');
    }
    /* the rest got lost and another message comes: none of it goes into the screen */
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    assert(ar8030_osd_push(&p, tel[0], 20u) == 0);
    assert(ar8030_osd_push(&p, tel[0], t0) == 0);
    assert(ar8030_osd_push(&p, tel[1], t1) == 1 && p.screen.cell[3][4] == 'S');
}

static void test_two_screens_one_push(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp1[16], dp2[16], msp1[48], msp2[48], tel[160];
    size_t d1 = 0u, d2 = 0u;
    dp1[d1++] = 0x35u;
    dp1[d1++] = 0u;
    dp1[d1++] = 0u;
    dp2[d2++] = 0x35u;
    dp2[d2++] = 0u;
    dp2[d2++] = 0u;
    d1 = dp_segment(dp1, d1, 0u, 0u, 0u, "1", 1u);
    d2 = dp_segment(dp2, d2, 1u, 0u, 0u, "2", 1u);
    const size_t ml1 = test_msp_osd_pack(msp1, dp1, d1);
    const size_t ml2 = test_msp_osd_pack(msp2, dp2, d2);
    const size_t t1 = test_tel_type2(tel, msp1, ml1);
    const size_t t2 = test_tel_type2(tel + t1, msp2, ml2);
    assert(ar8030_osd_push(&p, tel, t1 + t2) == 1);
    assert(p.screen.count == 2u);
    assert(p.screen.cell[0][0] == 0u && p.screen.cell[1][0] == '2');
}

int main(void) {
    test_msp_minimal_screen();
    test_msp_full_row_and_clear();
    test_msp_truncation();
    test_msp_long_multisegment();
    test_msp_bad_dp_and_chunks();
    test_msp_crc_func_reject();
    test_msp_oversize_and_resync();
    test_msp_direction_in();
    test_type2_split();
    test_two_screens_one_push();
    printf("ar8030_osd_msp_test: OK\n");
    return 0;
}