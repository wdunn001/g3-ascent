/*
 * fpvos_enlarge_open_missing_create_test.c — open fails when duss_hal_2d_create_instance is absent.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _DEFAULT_SOURCE
#undef NDEBUG
#include "fpvos_enlarge.h"

#include <assert.h>
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { TEST_ALARM_SEC = 120 };

static void arm_time_limit(void) {
    signal(SIGALRM, SIG_DFL);
    alarm(TEST_ALARM_SEC);
}

int duss_hal_2d_device_open(void *cfg, void **dev) {
    (void)cfg;
    *dev = (void *)1;
    return 0;
}
int duss_hal_2d_draw(void *inst, void *param) {
    (void)inst;
    (void)param;
    return 0;
}

int main(void) {
    arm_time_limit();
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    memset(&e, 0xcc, sizeof e);
    assert(fpvos_enlarge_open(&e, hal, 1440) == -1);
    fpvos_enlarge_close(&e); /* safe, and more than once */
    fpvos_enlarge_close(&e);
    printf("fpvos_enlarge_open_missing_create_test: ok\n");
    return 0;
}