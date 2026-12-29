/*
 * fpvos_enlarge_c2d_host_test.c — service/fpvos_enlarge.c HAL wiring and c2d_param fields.
 *
 * Window/crop geometry, statistics, and closing are expected as include/fpvos_enlarge.h says.
 * Characterization only, as no header or document here describes them: the c2d_param offsets,
 * caps and format and the open config bytes (test/fpvos_enlarge_test.c pins the same), which
 * error value is passed on, and that odd and zero sizes of rows reach the engine unchanged.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _DEFAULT_SOURCE
#undef NDEBUG
#include "fpvos_enlarge.h"

#include <assert.h>
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define C2D_OUT_WINDOW 2u
#define C2D_PLANE_CROP 4u
#define C2D_NV12 2u

enum { TEST_ALARM_SEC = 300 };

/* Characterization pins from service/fpvos_enlarge.c c2d_param (LP64). */
enum {
    OFF_PLANE0_FRAME = 0x38,
    OFF_PLANE1_FRAME = 0x70,
    OFF_CAP = 0x78,
    OFF_WINDOW = 0x7c,
    OFF_FORMAT = 0x8c,
    OFF_ONE = 0xb8,
    OFF_OUT = 0xc0,
    OFF_RESULT = 0xc8,
};

static void on_alarm(int sig) {
    (void)sig;
    fprintf(stderr, "fpvos_enlarge_c2d_host_test: time limit exceeded\n");
    _exit(124);
}

static void arm_time_limit(void) {
    signal(SIGALRM, on_alarm);
    alarm(TEST_ALARM_SEC);
}

static uint8_t g_blob_from[16], g_blob_to[16];
static void *g_frame_from = g_blob_from;
static void *g_frame_to = g_blob_to;
static int g_device_open_rc, g_create_rc, g_draw_rc;
static uint32_t g_draw_result;
static uint32_t g_recorded[4], g_crop[4];
static int g_mode_crop;
static int g_calls;
static uint32_t g_draw_elapsed_us;

/*
 * Deterministic monotonic clock for fpvos_enlarge_picture stats: only the stand-in draw
 * advances it, by g_draw_elapsed_us. It starts just before a full second, so that the
 * first picture crosses it.
 */
static uint64_t g_fake_now_us = 1999999u;
static int g_closes;

int clock_gettime(clockid_t clk_id, struct timespec *tp) {
    assert(clk_id == CLOCK_MONOTONIC);
    tp->tv_sec = (time_t)(g_fake_now_us / 1000000u);
    tp->tv_nsec = (long)((g_fake_now_us % 1000000u) * 1000u);
    return 0;
}

static void load_u32(const void *p, size_t off, uint32_t *out) {
    memcpy(out, (const uint8_t *)p + off, 4u);
}

static void *load_ptr(const void *p, size_t off) {
    void *v;
    memcpy(&v, (const uint8_t *)p + off, sizeof v);
    return v;
}

static int expect_common(const void *param, void *from, void *to) {
    const uint8_t *b = param;
    assert(b[5] == 1u); /* enable[0] */
    assert(b[4] == 0u && b[6] == 0u);
    assert(load_ptr(param, OFF_PLANE0_FRAME) == from);
    assert(load_ptr(param, OFF_OUT) == to);
    assert(load_ptr(param, OFF_PLANE1_FRAME) == NULL);
    uint32_t cap, fmt, one;
    load_u32(param, OFF_CAP, &cap);
    load_u32(param, OFF_FORMAT, &fmt);
    load_u32(param, OFF_ONE, &one);
    assert(cap == C2D_OUT_WINDOW && fmt == C2D_NV12 && one == 1u);
    return 0;
}

int duss_hal_2d_device_open(void *cfg, void **dev);
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst);
int duss_hal_2d_draw(void *inst, void *param);
int duss_hal_2d_device_close(void *dev);

int duss_hal_2d_device_open(void *cfg, void **dev) {
    assert(cfg);
    *dev = (void *)1;
    return g_device_open_rc;
}
int duss_hal_2d_device_close(void *dev) {
    assert(dev == (void *)1);
    g_closes++;
    return 0;
}
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst) {
    /* Characterization of the current open config in service/fpvos_enlarge.c. */
    assert(dev && cfg && cfg[0] == 0u && cfg[1] == 1u && cfg[2] == 1u);
    if (g_create_rc != 0) return g_create_rc;
    *inst = (void *)2;
    return 0;
}
int duss_hal_2d_draw(void *inst, void *param) {
    assert(inst == (void *)2);
    assert(expect_common(param, g_frame_from, g_frame_to) == 0);
    uint32_t plane_cap;
    load_u32(param, 0x08u, &plane_cap);
    uint32_t rect[4];
    memcpy(rect, (const uint8_t *)param + 0x0cu, sizeof rect);
    if (g_mode_crop) {
        assert(plane_cap == C2D_PLANE_CROP);
        assert(!memcmp(rect, g_crop, sizeof g_crop));
    } else {
        assert(plane_cap == 0u);
    }
    uint32_t window[4];
    memcpy(window, (const uint8_t *)param + OFF_WINDOW, sizeof window);
    assert(!memcmp(window, g_recorded, sizeof g_recorded));
    g_calls++;
    g_fake_now_us += g_draw_elapsed_us;
    if (g_draw_rc == 0) {
        uint32_t *rslot = (uint32_t *)((uint8_t *)param + OFF_RESULT);
        *rslot = g_draw_result;
    }
    return g_draw_rc;
}

static void reset_hal(void) {
    g_device_open_rc = 0;
    g_create_rc = 0;
    g_draw_rc = 0;
    g_draw_result = 0u;
    g_calls = 0;
    g_mode_crop = 0;
    g_draw_elapsed_us = 0u;
    g_closes = 0;
}

static void expect_picture_window(uint32_t w, uint32_t h) {
    g_mode_crop = 0;
    g_recorded[0] = 0u;
    g_recorded[1] = 0u;
    g_recorded[2] = w;
    g_recorded[3] = h;
}

static void expect_rows(uint32_t w, uint32_t from_y, uint32_t rows, uint32_t to_y) {
    g_mode_crop = 1;
    g_crop[0] = 0u;
    g_crop[1] = from_y;
    g_crop[2] = w;
    g_crop[3] = rows;
    g_recorded[0] = 0u;
    g_recorded[1] = to_y;
    g_recorded[2] = w;
    g_recorded[3] = rows;
}

static void test_open_ok(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    assert(e.width == 1920u && e.draw && e.inst == (void *)2 && e.n == 0u);
    assert(fpvos_enlarge_open(&e, hal, 0) == 0 && e.width == 0u);
}

static void test_open_fail(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    memset(&e, 0xff, sizeof e);

    reset_hal();
    g_device_open_rc = -1;
    assert(fpvos_enlarge_open(&e, hal, 1440) == -1);
    fpvos_enlarge_close(&e);
    assert(g_closes == 0); /* it was never open */

    reset_hal();
    g_create_rc = -1;
    memset(&e, 0xff, sizeof e);
    assert(fpvos_enlarge_open(&e, hal, 1920) == -1);
    fpvos_enlarge_close(&e);
    assert(g_closes == 1); /* it was: closed, and only once */
}

static void test_close(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    fpvos_enlarge_close(NULL);
    assert(g_closes == 0);
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0 && g_closes == 0);
    fpvos_enlarge_close(&e);
    fpvos_enlarge_close(&e);
    assert(g_closes == 1);
    /* and it can be opened again */
    assert(fpvos_enlarge_open(&e, hal, 1440) == 0);
    expect_picture_window(1440u, (uint32_t)FPVOS_ENLARGE_TO_H);
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0 && e.n == 1u);
    fpvos_enlarge_close(&e);
    assert(g_closes == 2);
}

static void test_picture_stats_and_errors(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    g_draw_elapsed_us = 40000u;
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);

    expect_picture_window(1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0);
    assert(e.n == 1u && g_calls == 1);
    assert(e.us_worst == 40000u && e.us_sum == 40000u);

    g_draw_elapsed_us = 2000u;
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0);
    assert(e.n == 2u && e.us_sum == 42000u && e.us_worst == 40000u);

    /* Failed pictures are not counted, however long they took */
    g_draw_elapsed_us = 90000u;
    g_draw_rc = -5;
    expect_picture_window(1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == -5 && e.n == 2u);

    g_draw_rc = 0;
    g_draw_result = 7u;
    expect_picture_window(1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 7 && e.n == 2u);

    g_draw_result = 0u;
    g_draw_rc = 1;
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 1);
    assert(e.n == 2u && e.us_sum == 42000u && e.us_worst == 40000u);

    /* A good one after them counts only its own time */
    g_draw_rc = 0;
    g_draw_elapsed_us = 50000u;
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0);
    assert(e.n == 3u && e.us_sum == 92000u && e.us_worst == 50000u);
}

static void test_picture_sum_past_32_bits(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    expect_picture_window(1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    g_draw_elapsed_us = 3000000000u;
    for (int i = 0; i < 3; i++) assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0);
    assert(e.n == 3u && e.us_sum == UINT64_C(9000000000) && e.us_worst == 3000000000u);
}

static void test_picture_supported_widths(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    static const int ws[] = { 1440, 1920 };
    for (size_t i = 0; i < sizeof ws / sizeof ws[0]; i++) {
        reset_hal();
        assert(fpvos_enlarge_open(&e, hal, ws[i]) == 0);
        expect_picture_window((uint32_t)ws[i], (uint32_t)FPVOS_ENLARGE_TO_H);
        g_calls = 0;
        assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0);
        assert(g_calls == 1);
    }
}

static void test_rows_matrix(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);

    static const int cases[][4] = {
        { 1920, 0, 1080, 0 }, { 1920, 16, 540, 540 }, { 0, 0, 0, 0 },
        { 2, 0, 2, 0 }, { 1280, 0, 720, 0 }, { 1440, 0, 720, 0 },
        { 1440, 720, 360, 720 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const int w = cases[i][0], fy = cases[i][1], rows = cases[i][2], ty = cases[i][3];
        expect_rows((uint32_t)w, (uint32_t)fy, (uint32_t)rows, (uint32_t)ty);
        g_draw_rc = 0;
        g_draw_result = 0u;
        assert(fpvos_enlarge_rows(&e, g_frame_to, g_frame_from, w, fy, rows, ty) == 0);
    }
}

/*
 * Every width up to the panel's, with odd and zero values too. The header asks callers for even
 * ones; for the others this only records that they are passed on unchanged, not that the real
 * engine takes them.
 */
static void test_rows_all_widths(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    static const int ns[] = { 0, 1, 2, 3, 16, 539, 540, 719, 720, 1079, 1080 };
    const size_t n = sizeof ns / sizeof ns[0];
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);
    for (int w = 0; w <= FPVOS_ENLARGE_TO_W; w++) {
        for (size_t i = 0; i < n; i++) {
            const int rows = ns[i], from_y = ns[(i + 1u) % n], to_y = ns[(i + 2u) % n];
            expect_rows((uint32_t)w, (uint32_t)from_y, (uint32_t)rows, (uint32_t)to_y);
            g_calls = 0;
            assert(fpvos_enlarge_rows(&e, g_frame_to, g_frame_from, w, from_y, rows, to_y) == 0);
            if (w && rows) assert(g_calls == 1);
        }
    }
    assert(e.n == 0u);
}

static void test_rows_skip_stats(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    expect_picture_window(1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    assert(fpvos_enlarge_picture(&e, g_frame_to, g_frame_from) == 0 && e.n == 1u);
    expect_rows(100u, 0u, 50u, 200u);
    assert(fpvos_enlarge_rows(&e, g_frame_to, g_frame_from, 100, 0, 50, 200) == 0);
    assert(e.n == 1u);
}

static void test_rows_errors(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);

    g_draw_rc = -3;
    expect_rows(640u, 0u, 16u, 0u);
    assert(fpvos_enlarge_rows(&e, g_frame_to, g_frame_from, 640, 0, 16, 0) == -3);

    g_draw_rc = 0;
    g_draw_result = 9u;
    expect_rows(640u, 0u, 16u, 0u);
    assert(fpvos_enlarge_rows(&e, g_frame_to, g_frame_from, 640, 0, 16, 0) == 9);
}

static void test_picture_distinct_buffers(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    reset_hal();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    expect_picture_window(1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    g_draw_rc = 0;
    g_draw_result = 0u;
    assert(fpvos_enlarge_picture(&e, g_blob_to, g_blob_from) == 0);
}

int main(void) {
    arm_time_limit();
    test_open_ok();
    test_open_fail();
    test_close();
    test_picture_stats_and_errors();
    test_picture_sum_past_32_bits();
    test_picture_supported_widths();
    test_rows_matrix();
    test_rows_all_widths();
    test_rows_skip_stats();
    test_rows_errors();
    test_picture_distinct_buffers();
    printf("fpvos_enlarge_c2d_host_test: ok\n");
    return 0;
}