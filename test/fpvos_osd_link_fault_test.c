/*
 * fpvos_osd_link_fault_test.c — send errors and the once-a-second rule, with a made-up clock.
 *
 * Linked with --wrap for sendto and clock_gettime. Expectations are those of fpvos_osd_link.h: a screen never blocks,
 * the same one goes out once a second only, tick returns 1 while the preload listens and has had a screen.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fpvos_osd_link_harness.h"

static int64_t g_now_ms = 5000;
static int g_send_errno; /* not 0: sendto() fails with it */
static int g_sends;

ssize_t __real_sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t to_len);
ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t to_len);
int __wrap_clock_gettime(clockid_t id, struct timespec *t);

ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t to_len) {
    g_sends++;
    assert(flags & MSG_DONTWAIT); /* "never blocks" */
    if (g_send_errno) {
        errno = g_send_errno;
        return -1;
    }
    return __real_sendto(fd, buf, len, flags, to, to_len);
}

int __wrap_clock_gettime(clockid_t id, struct timespec *t) {
    assert(id == CLOCK_MONOTONIC); /* the wall clock jumps */
    t->tv_sec = (time_t)(g_now_ms / 1000);
    t->tv_nsec = (long)(g_now_ms % 1000) * 1000000L;
    return 0;
}

static int got_screen(osd_link_fixture *f) {
    fpvos_osd_msg m;
    const ssize_t n = osd_fixture_recv(f, &m);
    if (n < 0) return 0;
    osd_assert_screen_datagram(n, &m);
    return 1;
}

static void open_listening(osd_link_fixture *f) {
    osd_fixture_root(f);
    osd_fixture_listen(f);
    assert(fpvos_osd_link_open(&f->link, f->root) == 0);
}

static void finish(osd_link_fixture *f) {
    fpvos_osd_link_close(&f->link);
    osd_fixture_cleanup(f);
}

/* The start times put the second across a change of tv_sec and across 2^31 and 2^32 ms */
static void test_same_screen_once_a_second(void) {
    static const int64_t starts[] = { 5000, 5999, INT64_C(2147483647) - 500, INT64_C(4294967295) - 500 };
    for (size_t i = 0; i < sizeof starts / sizeof starts[0]; i++) {
        osd_link_fixture f;
        open_listening(&f);
        ar8030_osd_screen s;
        osd_make_screen(&s, 1);
        g_now_ms = starts[i];
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        fpvos_osd_link_screen(&f.link, &s);
        assert(!got_screen(&f));
        g_now_ms = starts[i] + 999;
        fpvos_osd_link_screen(&f.link, &s);
        assert(!got_screen(&f));
        g_now_ms = starts[i] + 1001;
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        /* the second counts from the last one sent */
        g_now_ms = starts[i] + 1001 + 999;
        fpvos_osd_link_screen(&f.link, &s);
        assert(!got_screen(&f));
        /* another screen does not wait, nor does the first one after it */
        s.cell[3][3] ^= 1u;
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        s.cell[3][3] ^= 1u;
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        finish(&f);
    }
}

/* A screen that did not get through was not sent: it goes out as soon as it can */
static void test_failed_screen_is_not_a_repeat(void) {
    osd_link_fixture f;
    open_listening(&f);
    ar8030_osd_screen s;
    osd_make_screen(&s, 2);
    g_send_errno = EAGAIN;
    fpvos_osd_link_screen(&f.link, &s);
    g_send_errno = 0;
    assert(fpvos_osd_link_tick(&f.link, 1, 1) == 0); /* it has had none yet */
    fpvos_osd_link_screen(&f.link, &s);
    assert(got_screen(&f));

    s.cell[0][0] ^= 1u;
    g_send_errno = EAGAIN;
    fpvos_osd_link_screen(&f.link, &s);
    g_send_errno = 0;
    fpvos_osd_link_screen(&f.link, &s);
    assert(got_screen(&f));
    finish(&f);
}

/* A full queue or an interrupted call: the preload still listens */
static void test_busy_preload_keeps_the_ui(void) {
    static const int errs[] = { EAGAIN, EWOULDBLOCK, ENOBUFS, EINTR };
    for (size_t i = 0; i < sizeof errs / sizeof errs[0]; i++) {
        osd_link_fixture f;
        open_listening(&f);
        ar8030_osd_screen s;
        osd_make_screen(&s, 3);
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        g_send_errno = errs[i];
        assert(fpvos_osd_link_say(&f.link, 1, 2) == 0); /* the preload does not have it */
        assert(fpvos_osd_link_armed(&f.link, 1) == 0);
        assert(fpvos_osd_link_tick(&f.link, 1, 2) == 1);
        g_send_errno = 0;
        assert(fpvos_osd_link_tick(&f.link, 1, 2) == 1);
        finish(&f);
    }
}

/* Nobody there: no UI until the next preload has had a screen, which does not wait for the second to pass */
static void test_gone_preload_ends_the_ui(void) {
    static const int errs[] = { ECONNREFUSED, ENOENT };
    for (size_t i = 0; i < sizeof errs / sizeof errs[0]; i++) {
        osd_link_fixture f;
        open_listening(&f);
        ar8030_osd_screen s;
        osd_make_screen(&s, 4);
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        g_send_errno = errs[i];
        assert(fpvos_osd_link_tick(&f.link, 1, 2) == 0);
        g_send_errno = 0;
        assert(fpvos_osd_link_tick(&f.link, 1, 2) == 0);
        osd_drain(&f);
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        assert(fpvos_osd_link_tick(&f.link, 1, 2) == 1);
        finish(&f);
    }
}

/* close gives up on a preload that does not take its last message */
static void test_close_when_send_fails(void) {
    static const int errs[] = { EAGAIN, ECONNREFUSED, ENOENT };
    for (size_t i = 0; i < sizeof errs / sizeof errs[0]; i++) {
        osd_link_fixture f;
        open_listening(&f);
        ar8030_osd_screen s;
        osd_make_screen(&s, 5);
        fpvos_osd_link_screen(&f.link, &s);
        assert(got_screen(&f));
        g_send_errno = errs[i];
        fpvos_osd_link_close(&f.link);
        g_send_errno = 0;
        g_sends = 0;
        fpvos_osd_link_screen(&f.link, &s);
        assert(fpvos_osd_link_tick(&f.link, 1, 2) == 0);
        assert(fpvos_osd_link_say(&f.link, 1, 2) == 0);
        fpvos_osd_link_close(&f.link);
        assert(g_sends == 0);
        osd_fixture_cleanup(&f);
    }
}

int main(void) {
    osd_test_arm_deadline();
    test_same_screen_once_a_second();
    test_failed_screen_is_not_a_repeat();
    test_busy_preload_keeps_the_ui();
    test_gone_preload_ends_the_ui();
    test_close_when_send_fails();
    printf("fpvos_osd_link_fault_test: ok\n");
    return 0;
}
