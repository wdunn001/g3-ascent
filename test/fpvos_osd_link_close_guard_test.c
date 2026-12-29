/*
 * fpvos_osd_link_close_guard_test.c — the link's mutex and socket over failed opens and repeated closes.
 *
 * Linked with --wrap for pthread_mutex_init, _lock and _destroy, and for socket. When the link makes its mutex is its
 * own affair; what is checked is that each one made is destroyed exactly once and only used in between.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "fpvos_osd_link_harness.h"

#define MAX_LIVE 8

static pthread_mutex_t *g_live[MAX_LIVE];
static int g_inits, g_destroys;
static int g_socket_errno; /* not 0: socket() fails with it */
static int g_socket_failures;

int __real_pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr);
int __real_pthread_mutex_lock(pthread_mutex_t *mutex);
int __real_pthread_mutex_destroy(pthread_mutex_t *mutex);
int __real_socket(int domain, int type, int protocol);
int __wrap_pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr);
int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex);
int __wrap_pthread_mutex_destroy(pthread_mutex_t *mutex);
int __wrap_socket(int domain, int type, int protocol);

static int live_index(const pthread_mutex_t *mutex) {
    for (int i = 0; i < MAX_LIVE; i++)
        if (g_live[i] == mutex) return i;
    return -1;
}

int __wrap_pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr) {
    assert(live_index(mutex) < 0); /* initialised again without a destroy */
    const int slot = live_index(NULL);
    assert(slot >= 0);
    const int err = __real_pthread_mutex_init(mutex, attr);
    if (!err) {
        g_live[slot] = mutex;
        g_inits++;
    }
    return err;
}

int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex) {
    assert(live_index(mutex) >= 0);
    return __real_pthread_mutex_lock(mutex);
}

int __wrap_pthread_mutex_destroy(pthread_mutex_t *mutex) {
    const int slot = live_index(mutex);
    assert(slot >= 0); /* never initialised, or destroyed already */
    g_live[slot] = NULL;
    g_destroys++;
    return __real_pthread_mutex_destroy(mutex);
}

int __wrap_socket(int domain, int type, int protocol) {
    if (g_socket_errno) {
        g_socket_failures++;
        errno = g_socket_errno;
        return -1;
    }
    return __real_socket(domain, type, protocol);
}

static void assert_balanced(void) {
    assert(g_inits == g_destroys);
    for (int i = 0; i < MAX_LIVE; i++) assert(!g_live[i]);
}

/* fpvos_osd_link.h: after -1 "the other calls then do nothing" */
static void assert_inert(fpvos_osd_link *l) {
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(l, &s);
    assert(fpvos_osd_link_tick(l, 1, 1) == 0);
    assert(fpvos_osd_link_say(l, 1, 1) == 0);
    assert(fpvos_osd_link_armed(l, 1) == 0);
}

static int lowest_free_fd(void) {
    const int fd = __real_socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(fd >= 0);
    close(fd);
    return fd;
}

static void test_path_too_long(void) {
    fpvos_osd_link l;
    memset(&l, 0xA5, sizeof l);
    const size_t max = osd_max_run_root_bytes();
    char root[200];
    memset(root, 'p', max + 1u);
    root[max + 1u] = '\0';
    assert(fpvos_osd_link_open(&l, root) == -1);
    assert_inert(&l);
    fpvos_osd_link_close(&l);
    assert_balanced();
    fpvos_osd_link_close(&l);
    assert_balanced();
}

static void test_no_run_root(void) {
    fpvos_osd_link l;
    memset(&l, 0xA5, sizeof l);
    assert(fpvos_osd_link_open(&l, NULL) == -1);
    assert_inert(&l);
    fpvos_osd_link_close(&l);
    assert_balanced();
    fpvos_osd_link_close(&l);
    assert_balanced();
}

static void test_socket_fails(void) {
    static const int errs[] = { EMFILE, ENFILE, ENOBUFS, ENOMEM, EACCES };
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    const int fd = lowest_free_fd();
    for (size_t i = 0; i < sizeof errs / sizeof errs[0]; i++) {
        memset(&f.link, 0xA5, sizeof f.link);
        g_socket_failures = 0;
        g_socket_errno = errs[i];
        assert(fpvos_osd_link_open(&f.link, f.root) == -1);
        g_socket_errno = 0;
        assert(g_socket_failures == 1);
        assert_inert(&f.link);
        fpvos_osd_link_close(&f.link);
        assert_balanced();
        fpvos_osd_link_close(&f.link);
        assert_balanced();
        fpvos_osd_msg m;
        assert(osd_fixture_recv(&f, &m) < 0);
    }
    assert(lowest_free_fd() == fd);

    /* the next open works */
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    assert(fpvos_osd_link_say(&f.link, 1, 2) == 1);
    fpvos_osd_link_close(&f.link);
    assert_balanced();
    osd_fixture_cleanup(&f);
}

static void test_repeated_close(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    const int fd = lowest_free_fd();
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    for (int i = 0; i < 20; i++) {
        assert(fpvos_osd_link_open(&f.link, f.root) == 0);
        fpvos_osd_link_screen(&f.link, &s);
        assert(fpvos_osd_link_tick(&f.link, 1, 1) == 1);
        fpvos_osd_link_close(&f.link);
        assert_balanced();
        fpvos_osd_link_close(&f.link);
        assert_balanced();
        assert_inert(&f.link);
        osd_drain(&f);
    }
    assert(lowest_free_fd() == fd);
    osd_fixture_cleanup(&f);
}

int main(void) {
    osd_test_arm_deadline();
    test_path_too_long();
    test_no_run_root();
    test_socket_fails();
    test_repeated_close();
    printf("fpvos_osd_link_close_guard_test: ok\n");
    return 0;
}
