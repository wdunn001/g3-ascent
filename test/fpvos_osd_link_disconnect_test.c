/*
 * fpvos_osd_link_disconnect_test.c — teardown, closed-link inertness, listener loss on wire.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_osd_link_harness.h"

static void test_api_inert_after_close(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 9);
    fpvos_osd_link_screen(&f.link, &s);
    osd_drain(&f);
    fpvos_osd_link_close(&f.link);
    fpvos_osd_msg bye;
    ssize_t n = osd_fixture_recv(&f, &bye);
    osd_assert_short_datagram(n, &bye, FPVOS_OSD_BYE);

    fpvos_osd_link_screen(&f.link, &s);
    assert(fpvos_osd_link_tick(&f.link, 1, 1) == 0);
    assert(fpvos_osd_link_say(&f.link, 1, 1) == 0);
    assert(fpvos_osd_link_armed(&f.link, 1) == 0);
    fpvos_osd_link_close(&f.link);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) < 0);
    osd_fixture_cleanup(&f);
}

static void test_magic_bytes_on_wire(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    assert(fpvos_osd_link_say(&f.link, 2, 3) == 1);

    uint8_t raw[FPVOS_OSD_HEADER];
    ssize_t n = recv(f.in, raw, sizeof raw, MSG_DONTWAIT);
    assert(n == (ssize_t)FPVOS_OSD_HEADER);
    assert(raw[0] == 0x46u && raw[1] == 0x4fu && raw[2] == 0x53u && raw[3] == 0x32u); /* "FOS2" LE */
    assert(raw[4] == (uint8_t)FPVOS_OSD_SAY);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_failed_screen_does_not_start_alive_session(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 1);
    fpvos_osd_link_screen(&f.link, &s);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_tick(&f.link, 100, 50) == 0);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) < 0);
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_listener_gone_mid_session(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 12);
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);
    assert(fpvos_osd_link_tick(&f.link, 5, 10) == 1);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)FPVOS_OSD_HEADER);

    osd_fixture_drop_listener(&f);
    assert(fpvos_osd_link_tick(&f.link, 5, 10) == 0);
    s.cell[1][1]++;
    fpvos_osd_link_screen(&f.link, &s);

    osd_fixture_listen(&f);
    fpvos_osd_link_screen(&f.link, &s);
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_screen_datagram(n, &m);
    assert(fpvos_osd_link_tick(&f.link, 8, 9) == 1);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_reopen_after_close(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(&f.link, &s);
    osd_drain(&f);
    fpvos_osd_link_close(&f.link);
    osd_drain(&f);

    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_screen_datagram(n, &m);
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

int main(void) {
    osd_test_arm_deadline();
    test_api_inert_after_close();
    test_magic_bytes_on_wire();
    test_failed_screen_does_not_start_alive_session();
    test_listener_gone_mid_session();
    test_reopen_after_close();
    printf("fpvos_osd_link_disconnect_test: ok\n");
    return 0;
}