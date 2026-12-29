/*
 * fpvos_osd_link_close_guard_test.c — close/idempotence regressions (pthread_mutex_destroy).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_osd_link_harness.h"

int pthread_mutex_destroy_call_count;

int __real_pthread_mutex_destroy(pthread_mutex_t *mutex);

int __wrap_pthread_mutex_destroy(pthread_mutex_t *mutex) {
    pthread_mutex_destroy_call_count++;
    return __real_pthread_mutex_destroy(mutex);
}

static void test_failed_open_never_destroys_mutex(void) {
    pthread_mutex_destroy_call_count = 0;
    fpvos_osd_link l;
    osd_link_zero(&l);
    const size_t max = osd_max_run_root_bytes();
    char root[200];
    memset(root, 'p', max);
    root[max] = 'Q';
    root[max + 1u] = '\0';
    assert(fpvos_osd_link_open(&l, root) == -1);
    fpvos_osd_link_close(&l);
    fpvos_osd_link_close(&l);
    assert(pthread_mutex_destroy_call_count == 0);
}

static void test_close_is_idempotent(void) {
    pthread_mutex_destroy_call_count = 0;
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 0);
    fpvos_osd_link_screen(&f.link, &s);
    osd_drain(&f);
    fpvos_osd_link_close(&f.link);
    fpvos_osd_link_close(&f.link);
    assert(pthread_mutex_destroy_call_count == 1);
    fpvos_osd_link_screen(&f.link, &s);
    assert(fpvos_osd_link_tick(&f.link, 1, 1) == 0);
    osd_fixture_cleanup(&f);
}

int main(void) {
    osd_test_arm_deadline();
    test_failed_open_never_destroys_mutex();
    test_close_is_idempotent();
    printf("fpvos_osd_link_close_guard_test: ok\n");
    return 0;
}