/*
 * fpvos_enlarge_c2d_edges_host_test.c — every way the engine can report an error, sizes that callers
 * must not ask for, and a library without duss_hal_2d_device_close.
 *
 * include/fpvos_enlarge.h promises "not 0" for an error of the engine, not which value. For rows that
 * are not even it promises nothing: those calls only have to come back, without undefined behaviour
 * (this is built with UBSan). The parameter block is read by its field names only.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "../service/fpvos_enlarge.c" /* first: it asks the system headers for what it needs */

#undef NDEBUG
#include <assert.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

enum { TEST_ALARM_SEC = 300 };

static void on_alarm(int sig) {
    static const char msg[] = "fpvos_enlarge_c2d_edges_host_test: time limit exceeded\n";
    (void)sig;
    if (write(2, msg, sizeof msg - 1u) < 0) _exit(125);
    _exit(124);
}

static int g_device, g_instance, g_from, g_to; /* only their addresses count */
static int g_draw_rc;
static uint32_t g_result;

int duss_hal_2d_device_open(void *cfg, void **dev);
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst);
int duss_hal_2d_draw(void *inst, void *param);

int duss_hal_2d_device_open(void *cfg, void **dev) {
    (void)cfg;
    *dev = &g_device;
    return 0;
}

int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst) {
    (void)dev;
    (void)cfg;
    *inst = &g_instance;
    return 0;
}

int duss_hal_2d_draw(void *inst, void *param) {
    c2d_param *p = param;
    assert(inst == &g_instance);
    p->result = g_result;
    return g_draw_rc;
}

/* Either or both report an error, up to the ends of their ranges */
static const struct { int rc; uint32_t result; } g_errors[] = {
    { -2, 99u }, { 4, 99u }, { 1, UINT32_MAX }, { -1, 1u }, /* must not cancel out */
    { INT_MIN, 0u }, { INT_MAX, 0u }, { -1, 0u }, { 1, 0u },
    { 0, 1u }, { 0, 0x7fffffffu }, { 0, 0x80000000u }, { 0, UINT32_MAX },
};

static void test_errors(void *hal) {
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    for (size_t i = 0; i < sizeof g_errors / sizeof g_errors[0]; i++) {
        g_draw_rc = g_errors[i].rc;
        g_result = g_errors[i].result;
        assert(fpvos_enlarge_picture(&e, &g_to, &g_from) != 0);
        assert(fpvos_enlarge_rows(&e, &g_to, &g_from, 8, 0, 4, 0) != 0);
        assert(e.n == 0u);
        /* and it goes on after an error */
        g_draw_rc = 0;
        g_result = 0u;
        assert(fpvos_enlarge_rows(&e, &g_to, &g_from, 8, 0, 4, 0) == 0);
    }
    assert(fpvos_enlarge_picture(&e, &g_to, &g_from) == 0 && e.n == 1u);
    /* This library has no duss_hal_2d_device_close: closing is still safe, more than once */
    fpvos_enlarge_close(&e);
    fpvos_enlarge_close(&e);
}

/* Odd, zero, negative and huge: what is returned, or whether the engine is asked at all, is not promised */
static void test_rows_bad_sizes_come_back(void *hal) {
    static const int v[] = { 0, 1, 2, 3, 719, 1079, 1080, 1081, 1919, -1, -2, INT_MAX, INT_MIN };
    const size_t n = sizeof v / sizeof v[0];
    fpvos_enlarge e;
    g_draw_rc = 0;
    g_result = 0u;
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);
    for (size_t a = 0; a < n; a++)
        for (size_t b = 0; b < n; b++)
            for (size_t c = 0; c < n; c++)
                for (size_t d = 0; d < n; d++)
                    (void)fpvos_enlarge_rows(&e, &g_to, &g_from, v[a], v[b], v[c], v[d]);
    /* and good ones still work */
    assert(fpvos_enlarge_rows(&e, &g_to, &g_from, 2, 0, 2, 2) == 0);
    fpvos_enlarge_close(&e);
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(TEST_ALARM_SEC);
    void *hal = dlopen(NULL, RTLD_NOW);
    assert(hal);
    fpvos_enlarge_close(NULL);
    test_errors(hal);
    test_rows_bad_sizes_come_back(hal);
    printf("fpvos_enlarge_c2d_edges_host_test: ok\n");
    return 0;
}
