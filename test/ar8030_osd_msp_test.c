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
    static const char k_long[] = "A ROW THAT MAKES EACH PIECE LONGER THAN A REPORT IS";
    uint8_t dp[128], msp[160], tel[2][160], wire[320];
    size_t d = 0u;
    dp[d++] = 0x35u;
    dp[d++] = 0u;
    dp[d++] = 0u;
    d = dp_segment(dp, d, 3u, 4u, 0u, "SPLIT ACROSS PACKETS", 20u);
    d = dp_segment(dp, d, 5u, 0u, 0u, k_long, sizeof k_long - 1u);
    d = dp_segment(dp, d, 6u, 0u, 0u, "END", 3u);
    const size_t ml = test_msp_osd_pack(msp, dp, d), half = ml / 2u;
    const size_t t0 = test_tel_type2(tel[0], msp, half), t1 = test_tel_type2(tel[1], msp + half, ml - half);
    memcpy(wire, tel[0], t0);
    memcpy(wire + t0, tel[1], t1);
    for (size_t cut = 1u; cut < t0 + t1; cut++) {
        ar8030_osd_parser p;
        ar8030_osd_init(&p);
        int fresh = ar8030_osd_push(&p, wire, cut);
        fresh |= ar8030_osd_push(&p, wire + cut, t0 + t1 - cut);
        assert(fresh == 1 && p.screen.count == 1u);
        assert(!memcmp(&p.screen.cell[3][4], "SPLIT ACROSS PACKETS", 20u));
        assert(!memcmp(p.screen.cell[5], k_long, sizeof k_long - 1u) && p.screen.cell[6][2] == 'D');
    }
    for (size_t piece = 1u; piece <= t0 + t1; piece++) {
        ar8030_osd_parser p;
        ar8030_osd_init(&p);
        int fresh = 0;
        for (size_t at = 0u; at < t0 + t1; at += piece)
            fresh += ar8030_osd_push(&p, wire + at, t0 + t1 - at < piece ? t0 + t1 - at : piece);
        assert(fresh == 1 && p.screen.count == 1u);
        assert(!memcmp(&p.screen.cell[3][4], "SPLIT ACROSS PACKETS", 20u));
    }
    /* the rest got lost and another message comes: none of it goes into the screen */
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    assert(ar8030_osd_push(&p, tel[0], 20u) == 0);
    assert(ar8030_osd_push(&p, tel[0], t0) == 0);
    assert(ar8030_osd_push(&p, tel[1], t1) == 1 && p.screen.cell[3][4] == 'S');
}

/* Reports whose header is cut within its 7 bytes, behind bytes that look like one: each counts once. A whole message in the
 * next packet means that the rest of the cut one got lost: only the whole one counts then. */
static void test_report_header_split(void) {
    static const uint8_t junk[7] = { 0xfe, 0xa5, 0x01, 0xfe, 0xfe, 0xa5, 0xfe };
    uint8_t wire[7 + 46 + 23], other[23];
    memset(wire, 0, sizeof wire);
    memcpy(wire, junk, sizeof junk);
    test_fe_a5_hdr(wire + 7, 4u, 39u, 5u);
    wire[7 + 7] = 33u;
    wire[7 + 15] = 200u;
    wire[7 + 35] = 3u;
    wire[7 + 36] = 80u;
    wire[7 + 43] = 9u;
    wire[7 + 44] = 5u;
    test_fe_a5_hdr(wire + 7 + 46, 5u, 16u, 4u);
    wire[7 + 46 + 21] = 1u;
    memset(other, 0, sizeof other);
    test_fe_a5_hdr(other, 6u, 16u, 4u);
    for (size_t cut = 7u; cut < 7u + 7u; cut++) {
        ar8030_osd_parser p;
        ar8030_osd_init(&p);
        assert(ar8030_osd_push(&p, wire, cut) == 0 && p.air.count == 0u);
        assert(ar8030_osd_push(&p, wire + cut, sizeof wire - cut) == 0);
        assert(p.air.count == 1u && p.air.temp_c == 33 && p.air.power == 200u && p.air.dbm4 == 80u);
        assert(p.air.low_power == 1 && p.air.encoder == 1 && p.air.no_picture == 9u && p.air.not_sent == 5u);
        assert(p.air.versions == 1u && p.air.low_setting == 1);

        ar8030_osd_init(&p);
        assert(ar8030_osd_push(&p, wire, cut) == 0);
        assert(ar8030_osd_push(&p, other, sizeof other) == 0);
        assert(p.air.count == 0u && p.air.versions == 1u && p.air.low_setting == 0);
    }
}

/* Other messages between the two of one screen: a report behind a stray byte, and an info message in two pieces. All count, and
 * nothing of them gets into the screen. */
static void test_other_messages_inside_screen(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[64], msp[96], tel[96], other[128];
    size_t d = 0u;
    dp[d++] = 0x35u;
    dp[d++] = 0u;
    dp[d++] = 0u;
    d = dp_segment(dp, d, 7u, 1u, 0u, "WHOLE", 5u);
    const size_t ml = test_msp_osd_pack(msp, dp, d), half = ml / 2u;
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, half)) == 0);
    assert(p.msp_len == half && p.msp_left == 0u);

    memset(other, 0, sizeof other);
    other[0] = 0x24u; /* '$' */
    test_fe_a5_hdr(other + 1, 3u, 39u, 5u);
    other[1 + 7] = 41u;
    assert(ar8030_osd_push(&p, other, 1u + 7u + 39u) == 0);
    assert(p.air.count == 1u && p.air.temp_c == 41);

    const size_t all = test_info_frame_build(other, sizeof other, "model=Between\n", 14u);
    assert(all > 20u);
    assert(ar8030_osd_push(&p, other, 12u) == 0);
    assert(ar8030_osd_push(&p, other + 12, all - 12u) == 0);
    assert(p.air.models == 1u && !strcmp(p.air.model, "Between"));

    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp + half, ml - half)) == 1);
    assert(!memcmp(&p.screen.cell[7][1], "WHOLE", 5u));
}

/* A type-2 header with a wrong checksum that reaches past the packet is no message: what is behind it in this packet and in the
 * next one still counts. */
static void test_type2_bad_header_past_end(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t buf[12 + 23];
    memset(buf, 0, sizeof buf);
    test_fe_a5_hdr(buf, 1u, 3000u, 2u);
    buf[2] ^= 1u;
    test_fe_a5_hdr(buf + 12, 2u, 16u, 4u);
    assert(ar8030_osd_push(&p, buf, sizeof buf) == 0);
    assert(p.air.versions == 1u && p.msp_left == 0u && p.msp_len == 0u);
    buf[11] = 0x11u;
    assert(ar8030_osd_push(&p, buf + 11, sizeof buf - 11u) == 0);
    assert(p.air.versions == 2u);
}

/* Sends `ml` bytes of MSP in type-2 messages of up to 1000 bytes. */
static int push_msp(ar8030_osd_parser *p, const uint8_t *msp, size_t ml) {
    uint8_t tel[1100];
    int fresh = 0;
    for (size_t at = 0u; at < ml; at += 1000u)
        fresh |= ar8030_osd_push(p, tel, test_tel_type2(tel, msp + at, ml - at < 1000u ? ml - at : 1000u));
    return fresh;
}

/* The longest screen it takes, over many messages, and one a byte longer: that one is dropped and the next still counts. */
static void test_msp_exact_limit(void) {
    static uint8_t dp[AR8030_MSP_MAX_SIZE + 1u], msp[AR8030_MSP_MAX_SIZE + 10u];
    static ar8030_osd_parser p;
    char fill[50];
    memset(fill, 'f', sizeof fill);
    ar8030_osd_init(&p);
    size_t d = 3u;
    dp[0] = 0x35u;
    while (AR8030_MSP_MAX_SIZE - d >= 60u) d = dp_segment(dp, d, 0u, 0u, 0u, fill, sizeof fill);
    const size_t last = AR8030_MSP_MAX_SIZE - d - 4u; /* up to the limit */
    assert(last >= 2u && last <= AR8030_OSD_COLS);
    memset(fill, 'e', sizeof fill);
    assert(last <= sizeof fill);
    d = dp_segment(dp, d, 19u, 0u, 2u, fill, last);
    assert(d == AR8030_MSP_MAX_SIZE);
    assert(push_msp(&p, msp, test_msp_osd_pack(msp, dp, d)) == 1);
    assert(p.screen.count == 1u && p.screen.cell[0][49] == 'f');
    assert(p.screen.cell[19][last - 1u] == 'e' && p.screen.attr[19][last - 1u] == 2u);

    dp[d] = 0u;
    const size_t over = test_msp_osd_pack(msp, dp, d + 1u);
    assert(push_msp(&p, msp, 8u) == 0 && p.msp_len == 0u); /* already its header says so */
    assert(push_msp(&p, msp, over) == 0);
    assert(p.screen.count == 1u);
    d = dp_segment(dp, 3u, 4u, 0u, 0u, "ok", 2u);
    assert(push_msp(&p, msp, test_msp_osd_pack(msp, dp, d)) == 1);
    assert(p.screen.count == 2u && p.screen.cell[4][0] == 'o' && p.screen.cell[19][0] == 0u);
}

/* The end of a lost message whose sum happens to fit the next one's first bytes: that next one is read on its own. */
static void test_held_header_that_fits_the_next(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t ver[23];
    memset(ver, 0, sizeof ver);
    test_fe_a5_hdr(ver, 4u, 16u, 4u);
    assert(ver[2] == 5u); /* would be the type of a report */
    static const uint8_t k_held[4] = { 0xfe, 0xa5, (0xfe + 0xa5) & 0xff, 0 };
    assert(ar8030_osd_push(&p, k_held, sizeof k_held) == 0);
    assert(ar8030_osd_push(&p, ver, sizeof ver) == 0);
    assert(p.air.count == 0u && p.air.versions == 1u);
}

/* What looks like a message inside a type-2 one is part of it. */
static void test_message_inside_type2(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t dp[32], msp[64], tel[96], ver[23];
    memset(ver, 0, sizeof ver);
    test_fe_a5_hdr(ver, 4u, 16u, 4u);
    memcpy(dp, "\x35\x00\x00", 3u);
    const size_t d = dp_segment(dp, 3u, 8u, 0u, 0u, (const char *)ver, sizeof ver);
    assert(ar8030_osd_push(&p, tel, test_tel_type2(tel, msp, test_msp_osd_pack(msp, dp, d))) == 1);
    assert(!memcmp(p.screen.cell[8], ver, sizeof ver));
    assert(p.air.versions == 0u);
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
    test_report_header_split();
    test_other_messages_inside_screen();
    test_type2_bad_header_past_end();
    test_held_header_that_fits_the_next();
    test_message_inside_type2();
    test_msp_exact_limit();
    test_two_screens_one_push();
    printf("ar8030_osd_msp_test: OK\n");
    return 0;
}
