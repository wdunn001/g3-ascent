/*
 * fpvos_enlarge_c2d_edges_host_test.c — draw return vs result slot; header-sized jobs.
 *
 * Expectations from include/fpvos_enlarge.h (1080-row output, even row widths).
 * Odd width/row counts and negative row indices are passed through as uint32_t fields.
 * Byte offsets pinned from service/fpvos_enlarge.c (c2d_param, LP64).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _DEFAULT_SOURCE
#undef NDEBUG
#include "fpvos_enlarge.h"

#include <assert.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

enum { TEST_ALARM_SEC = 300 };

#define OFF_PLANE0_FRAME 0x38u
#define OFF_OUT 0xc0u
#define OFF_WINDOW 0x7cu
#define OFF_RESULT 0xc8u
#define C2D_PLANE_CROP 4u

static void on_alarm(int sig) {
    (void)sig;
    fprintf(stderr, "fpvos_enlarge_c2d_edges_host_test: time limit exceeded\n");
    _exit(124);
}

static void arm_time_limit(void) {
    signal(SIGALRM, on_alarm);
    alarm(TEST_ALARM_SEC);
}

static uint8_t g_blob_from[16], g_blob_to[16];
static void *g_from = g_blob_from;
static void *g_to = g_blob_to;
static int g_draw_rc;
static uint32_t g_result;
static uint32_t g_expect[4], g_crop[4];
static int g_crop_mode;

static int hal_draw(void *inst, void *param) {
    (void)inst;
    void *plane0;
    void *out;
    memcpy(&plane0, (uint8_t *)param + OFF_PLANE0_FRAME, sizeof plane0);
    memcpy(&out, (uint8_t *)param + OFF_OUT, sizeof out);
    assert(plane0 == g_from && out == g_to);
    uint32_t plane_cap;
    memcpy(&plane_cap, (uint8_t *)param + 0x08u, 4u);
    uint32_t window[4];
    memcpy(window, (uint8_t *)param + OFF_WINDOW, sizeof window);
    assert(!memcmp(window, g_expect, sizeof g_expect));
    if (g_crop_mode) {
        assert(plane_cap == C2D_PLANE_CROP);
        uint32_t rect[4];
        memcpy(rect, (uint8_t *)param + 0x0cu, sizeof rect);
        assert(!memcmp(rect, g_crop, sizeof g_crop));
    }
    uint32_t *rslot = (uint32_t *)((uint8_t *)param + OFF_RESULT);
    *rslot = g_result;
    return g_draw_rc;
}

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
int duss_hal_2d_draw(void *inst, void *param) { return hal_draw(inst, param); }

static void set_window(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    g_expect[0] = x;
    g_expect[1] = y;
    g_expect[2] = w;
    g_expect[3] = h;
}

static void set_crop(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    g_crop[0] = x;
    g_crop[1] = y;
    g_crop[2] = w;
    g_crop[3] = h;
}

static void test_draw_return_beats_result_picture(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    set_window(0u, 0u, 1920u, (uint32_t)FPVOS_ENLARGE_TO_H);
    g_crop_mode = 0;
    g_draw_rc = -2;
    g_result = 99u;
    assert(fpvos_enlarge_picture(&e, g_to, g_from) == -2 && e.n == 0u);
    g_draw_rc = 4;
    assert(fpvos_enlarge_picture(&e, g_to, g_from) == 4 && e.n == 0u);
}

static void test_draw_return_beats_result_rows(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);
    g_crop_mode = 1;
    set_crop(0u, 0u, 8u, 4u);
    set_window(0u, 0u, 8u, 4u);
    g_draw_rc = -7;
    g_result = 11u;
    assert(fpvos_enlarge_rows(&e, g_to, g_from, 8, 0, 4, 0) == -7);
    g_draw_rc = 3;
    assert(fpvos_enlarge_rows(&e, g_to, g_from, 8, 0, 4, 0) == 3);
}

static void test_rows_even_width_from_header(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);
    g_crop_mode = 1;
    g_draw_rc = 0;
    g_result = 0u;
    set_crop(0u, 16u, 1280u, 720u);
    set_window(0u, 200u, 1280u, 720u);
    assert(fpvos_enlarge_rows(&e, g_to, g_from, 1280, 16, 720, 200) == 0);
}

static void test_picture_1440_width(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, hal, 1440) == 0);
    set_window(0u, 0u, 1440u, (uint32_t)FPVOS_ENLARGE_TO_H);
    g_crop_mode = 0;
    g_draw_rc = 0;
    g_result = 0u;
    assert(fpvos_enlarge_picture(&e, g_to, g_from) == 0 && e.n == 1u);
}

static void test_rows_odd_and_negative_indices(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);
    g_crop_mode = 1;
    g_draw_rc = 0;
    g_result = 0u;

    const int w = 7;
    const int from_y = -1;
    const int rows = 5;
    const int to_y = -2;
    set_crop(0u, (uint32_t)from_y, (uint32_t)w, (uint32_t)rows);
    set_window(0u, (uint32_t)to_y, (uint32_t)w, (uint32_t)rows);
    assert(fpvos_enlarge_rows(&e, g_to, g_from, w, from_y, rows, to_y) == 0);

    g_draw_rc = 0;
    set_crop(0u, 0u, 1u, 1u);
    set_window(0u, 0u, 1u, 1u);
    assert(fpvos_enlarge_rows(&e, g_to, g_from, 1, 0, 1, 0) == 0);
}

int main(void) {
    arm_time_limit();
    test_draw_return_beats_result_picture();
    test_draw_return_beats_result_rows();
    test_rows_even_width_from_header();
    test_picture_1440_width();
    test_rows_odd_and_negative_indices();
    printf("fpvos_enlarge_c2d_edges_host_test: ok\n");
    return 0;
}