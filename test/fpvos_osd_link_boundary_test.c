/*
 * fpvos_osd_link_boundary_test.c — edge cases for osd.sock sender and preload rules.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_osd_link_harness.h"

/* Every type value in fpvos_osd_link.h and a few past the end (osd_feed.c ignores unknown types). */
static void test_preload_type_matrix(void) {
    fpvos_osd_msg m = { .magic = FPVOS_OSD_MAGIC };
    const uint32_t shorts[] = { FPVOS_OSD_ALIVE, FPVOS_OSD_BYE, FPVOS_OSD_SAY, FPVOS_OSD_ARMED };
    for (size_t i = 0; i < sizeof shorts / sizeof shorts[0]; i++) {
        m.type = shorts[i];
        assert(osd_preload_verdict_of(FPVOS_OSD_HEADER, &m) == OSD_PRELOAD_ACCEPT_SHORT);
        assert(osd_preload_verdict_of(FPVOS_OSD_HEADER + 1, &m) == OSD_PRELOAD_ACCEPT_SHORT);
    }

    m.type = FPVOS_OSD_SCREEN;
    assert(osd_preload_verdict_of((ssize_t)sizeof m, &m) == OSD_PRELOAD_ACCEPT_SCREEN);

    m.type = 0u;
    assert(osd_preload_verdict_of(FPVOS_OSD_HEADER, &m) == OSD_PRELOAD_DROP_TYPE);
    m.type = 6u;
    assert(osd_preload_verdict_of(FPVOS_OSD_HEADER, &m) == OSD_PRELOAD_DROP_TYPE);
    m.type = UINT32_MAX;
    assert(osd_preload_verdict_of(FPVOS_OSD_HEADER, &m) == OSD_PRELOAD_DROP_TYPE);

    m.type = FPVOS_OSD_SCREEN;
    m.magic = FPVOS_OSD_MAGIC - 1u;
    assert(osd_preload_verdict_of((ssize_t)sizeof m, &m) == OSD_PRELOAD_DROP_MAGIC);
}

/* DisplayPort font page is attr & 3 (ar8030_osd.h); unrelated attr bits must not leak. */
static void test_page_mask_corners(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);

    ar8030_osd_screen s;
    memset(&s, 0, sizeof s);
    const uint8_t attrs[] = { 0, 1, 2, 3, 4, 255 };
    for (size_t i = 0; i < sizeof attrs / sizeof attrs[0]; i++) {
        s.attr[0][0] = attrs[i];
        s.cell[0][0] = (uint8_t)(17u + (uint8_t)i);
        fpvos_osd_link_screen(&f.link, &s);
        fpvos_osd_msg got;
        ssize_t n = osd_fixture_recv(&f, &got);
        osd_expect_preload_ok(n, &got, OSD_PRELOAD_ACCEPT_SCREEN);
        assert(got.page[0][0] == (attrs[i] & 3u));
        assert(got.cell[0][0] == s.cell[0][0]);
    }

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_screen_resend_on_page_only_change(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);

    ar8030_osd_screen s;
    osd_make_screen(&s, 8);
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);

    s.attr[2][7] ^= 1u; /* toggles low page bit (attr & 3), not cell */
    fpvos_osd_link_screen(&f.link, &s);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);
    assert(m.page[2][7] == (s.attr[2][7] & 3u));

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

/* Zero-init must be safe: fd 0 is stdin, not an open UI link. */
static void test_open_on_zeroed_link(void) {
    fpvos_osd_link l;
    memset(&l, 0, sizeof l);

    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&l, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 6);
    fpvos_osd_link_screen(&l, &s);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_expect_preload_ok(n, &m, OSD_PRELOAD_ACCEPT_SCREEN);
    fpvos_osd_link_close(&l);
    osd_fixture_cleanup(&f);
}

/* fpvos_osd_link.h: after open failure the rest must not touch an invalid link. */
static void test_failed_open_is_inert(void) {
    fpvos_osd_link l;
    const size_t max = osd_max_run_root_bytes();
    char root[200];
    memset(root, 'q', max);
    root[max] = 'Z';
    root[max + 1u] = '\0';
    assert(fpvos_osd_link_open(&l, root) == -1);
    assert(l.fd == -1);

    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(&l, &s);
    assert(fpvos_osd_link_tick(&l, 1, 1) == 0);
    assert(fpvos_osd_link_say(&l, 2, 3) == 0);
    assert(fpvos_osd_link_armed(&l, 1) == 0);
    fpvos_osd_link_close(&l);
    fpvos_osd_link_close(&l);

    root[max] = '\0';
    assert(fpvos_osd_link_open(&l, root) == 0);
    fpvos_osd_link_close(&l);
}

static void test_grid_corners_on_wire(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);

    ar8030_osd_screen s;
    memset(&s, 0, sizeof s);
    s.cell[0][0] = '0';
    s.attr[0][0] = 1;
    s.cell[AR8030_OSD_ROWS - 1][AR8030_OSD_COLS - 1] = 'Z';
    s.attr[AR8030_OSD_ROWS - 1][AR8030_OSD_COLS - 1] = 2;

    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_expect_preload_ok(n, &m, OSD_PRELOAD_ACCEPT_SCREEN);
    assert(m.magic == FPVOS_OSD_MAGIC && m.type == FPVOS_OSD_SCREEN);
    assert(m.cell[0][0] == '0' && m.page[0][0] == 1);
    assert(m.cell[AR8030_OSD_ROWS - 1][AR8030_OSD_COLS - 1] == 'Z');
    assert(m.page[AR8030_OSD_ROWS - 1][AR8030_OSD_COLS - 1] == 2);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_alive_never_before_first_screen(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);

    for (int q = 0; q <= 100; q += 100)
        assert(fpvos_osd_link_tick(&f.link, 0, q) == 0);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) < 0);

    assert(fpvos_osd_link_armed(&f.link, 0) == 1);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) > 0);
    assert(fpvos_osd_link_tick(&f.link, 50, 75) == 0);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) < 0);

    ar8030_osd_screen s;
    osd_make_screen(&s, 1);
    fpvos_osd_link_screen(&f.link, &s);
    osd_drain(&f);
    assert(fpvos_osd_link_tick(&f.link, 50, 75) == 1);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

int main(void) {
    test_open_on_zeroed_link();
    test_preload_type_matrix();
    test_page_mask_corners();
    test_screen_resend_on_page_only_change();
    test_failed_open_is_inert();
    test_grid_corners_on_wire();
    test_alive_never_before_first_screen();
    printf("fpvos_osd_link_boundary_test: ok\n");
    return 0;
}