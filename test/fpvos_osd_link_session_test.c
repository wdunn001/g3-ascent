/*
 * fpvos_osd_link_session_test.c — open failures, listener loss, and session teardown.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "fpvos_osd_link_harness.h"

static void test_open_null_and_retry(void) {
    fpvos_osd_link l;
    memset(&l, 0, sizeof l);
    assert(fpvos_osd_link_open(&l, NULL) == -1);
    assert(l.fd == -1);
    memset(&l, 0xA5, sizeof l);
    assert(fpvos_osd_link_open(&l, NULL) == -1);
    assert(l.fd == -1);

    osd_link_fixture f;
    osd_fixture_root(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    fpvos_osd_link_close(&f.link);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_open_path_too_long(void) {
    const size_t max = osd_max_run_root_bytes();
    char root[200];
    memset(root, 'x', max);
    root[max] = '\0';

    fpvos_osd_link l;
    osd_link_zero(&l);
    assert(fpvos_osd_link_open(&l, root) == 0);
    fpvos_osd_link_close(&l);

    root[max] = 'y';
    root[max + 1u] = '\0';
    assert(fpvos_osd_link_open(&l, root) == -1);
    assert(l.fd == -1);
    /* A failed open must be safe to follow with a good path. */
    root[max] = '\0';
    assert(fpvos_osd_link_open(&l, root) == 0);
    fpvos_osd_link_close(&l);
}

static void test_no_listener_is_silent(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(&f.link, &s);
    assert(fpvos_osd_link_say(&f.link, 1, 2) == 0);
    assert(fpvos_osd_link_armed(&f.link, 0) == 0);
    assert(fpvos_osd_link_tick(&f.link, 100, 50) == 0);
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_say_before_screen_when_listening(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    assert(fpvos_osd_link_tick(&f.link, 1, 1) == 0);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) < 0);
    assert(fpvos_osd_link_say(&f.link, 9, 10) == 1);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_short_datagram(n, &m, m.type);
    assert(m.type == FPVOS_OSD_SAY);
    fpvos_osd_link_close(&f.link);
    osd_assert_only_bye(&f);
    osd_fixture_cleanup(&f);
}

/* A preload that dies leaves its socket file behind; the next one unlinks it (osd_feed_start) */
static void test_listener_dies_and_leaves_its_file(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 5);
    fpvos_osd_link_screen(&f.link, &s);
    assert(fpvos_osd_link_tick(&f.link, 1, 2) == 1);

    close(f.in);
    f.in = -1;
    assert(access(f.path, F_OK) == 0);
    assert(fpvos_osd_link_say(&f.link, 1, 2) == 0);
    assert(fpvos_osd_link_armed(&f.link, 1) == 0);
    assert(fpvos_osd_link_tick(&f.link, 1, 2) == 0);

    assert(unlink(f.path) == 0);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_tick(&f.link, 1, 2) == 0); /* this one has had no screen */
    osd_drain(&f);
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_screen_datagram(n, &m);
    assert(fpvos_osd_link_tick(&f.link, 1, 2) == 1);
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_listener_restart(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 2);
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);
    assert(fpvos_osd_link_tick(&f.link, 99, 88) == 1);

    osd_fixture_drop_listener(&f);
    assert(fpvos_osd_link_tick(&f.link, 99, 88) == 0);
    osd_drain(&f);

    osd_fixture_listen(&f);
    fpvos_osd_link_screen(&f.link, &s);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);
    assert(fpvos_osd_link_tick(&f.link, 11, 22) == 1);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)FPVOS_OSD_HEADER && m.type == FPVOS_OSD_ALIVE);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_close_says_bye_after_screen(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    assert(fpvos_osd_link_say(&f.link, 1, 1) == 1);
    osd_drain(&f);
    fpvos_osd_link_close(&f.link);
    osd_assert_only_bye(&f);

    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 4);
    fpvos_osd_link_screen(&f.link, &s);
    osd_drain(&f);
    fpvos_osd_link_close(&f.link);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_short_datagram(n, &m, m.type);
    assert(m.type == FPVOS_OSD_BYE);
    osd_fixture_cleanup(&f);
}

static void test_send_buffer_pressure_keeps_session(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    int tiny = 1024;
    assert(setsockopt(f.in, SOL_SOCKET, SO_RCVBUF, &tiny, sizeof tiny) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(&f.link, &s);
    osd_drain(&f);

    int refused = 0;
    for (int i = 0; i < 20000; i++) {
        if (!fpvos_osd_link_say(&f.link, i, i + 1)) {
            refused = 1;
            break;
        }
    }
    assert(refused == 1);

    assert(fpvos_osd_link_tick(&f.link, 7, 8) == 1);
    osd_drain(&f);
    s.cell[0][1] ^= 0xA7u;
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    assert(n == (ssize_t)sizeof m && m.cell[0][1] == s.cell[0][1]);
    assert(fpvos_osd_link_tick(&f.link, 7, 8) == 1);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_failed_open_does_not_tick(void) {
    fpvos_osd_link l;
    osd_link_zero(&l);
    char root[200];
    memset(root, 'z', sizeof root - 1u);
    root[sizeof root - 1u] = '\0';
    assert(fpvos_osd_link_open(&l, root) == -1);
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(&l, &s);
    assert(fpvos_osd_link_tick(&l, 1, 1) == 0);
    assert(fpvos_osd_link_say(&l, 1, 1) == 0);
}

int main(void) {
    osd_test_arm_deadline();
    test_open_null_and_retry();
    test_open_path_too_long();
    test_no_listener_is_silent();
    test_say_before_screen_when_listening();
    test_listener_restart();
    test_listener_dies_and_leaves_its_file();
    test_close_says_bye_after_screen();
    test_send_buffer_pressure_keeps_session();
    test_failed_open_does_not_tick();
    printf("fpvos_osd_link_session_test: ok\n");
    return 0;
}