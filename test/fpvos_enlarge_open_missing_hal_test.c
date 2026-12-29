/*
 * fpvos_enlarge_open_missing_hal_test.c — fpvos_enlarge_open when dlsym cannot find duss_hal_2d_draw.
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
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { TEST_ALARM_SEC = 120 };

static void arm_time_limit(void) {
    signal(SIGALRM, SIG_DFL);
    alarm(TEST_ALARM_SEC);
}

/* Only device_open / create; no duss_hal_2d_draw in this link unit. */
int duss_hal_2d_device_open(void *cfg, void **dev) {
    (void)cfg;
    *dev = (void *)1;
    return 0;
}
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst) {
    (void)dev;
    (void)cfg;
    *inst = (void *)2;
    return 0;
}

int main(void) {
    arm_time_limit();
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    memset(&e, 0xaa, sizeof e);
    assert(fpvos_enlarge_open(&e, hal, 1280) == -1);
    fpvos_enlarge_close(&e); /* safe, and more than once */
    fpvos_enlarge_close(&e);
    printf("fpvos_enlarge_open_missing_hal_test: ok\n");
    return 0;
}