/*
 * fpvos_enlarge_width_host_test.c — fpvos_enlarge_width(): sizes, aspects, and bad input.
 *
 * Accepted (w,h) pairs are derived from include/fpvos_enlarge.h:
 * heights are only 720 or 864, and accepted aspects are 16:9 or 4:3.
 * The exhaustive scan expects 0 for every other pair (no cross-multiplication oracle).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _DEFAULT_SOURCE
#undef NDEBUG
#include "fpvos_enlarge.h"

#include <assert.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { TEST_ALARM_SEC = 300 };

static void on_alarm(int sig) {
    (void)sig;
    fprintf(stderr, "fpvos_enlarge_width_host_test: time limit exceeded\n");
    _exit(124);
}

static void arm_time_limit(void) {
    signal(SIGALRM, on_alarm);
    alarm(TEST_ALARM_SEC);
}

/* Golden pairs derived from {720, 864} and {16:9, 4:3}. */
static int expect_golden_table(int w, int h) {
    static const struct { int w, h, out_w; } accepted[] = {
        { 1280, 720, 1920 },
        { 1536, 864, 1920 },
        { 960, 720, 1440 },
        { 1152, 864, 1440 },
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        if (accepted[i].w == w && accepted[i].h == h) return accepted[i].out_w;
    }
    return 0;
}

static void one(int w, int h) {
    assert(fpvos_enlarge_width(w, h) == expect_golden_table(w, h));
}

static void documented_golden_pairs(void) {
    assert(fpvos_enlarge_width(1280, 720) == 1920);
    assert(fpvos_enlarge_width(1536, 864) == 1920);
    assert(fpvos_enlarge_width(960, 720) == 1440);
    assert(fpvos_enlarge_width(1152, 864) == 1440);
}

static void known_vectors(void) {
    documented_golden_pairs();
    assert(fpvos_enlarge_width(0, 720) == 0);
    assert(fpvos_enlarge_width(0, 864) == 0);
    assert(fpvos_enlarge_width(1920, 1080) == 0);
    assert(fpvos_enlarge_width(1856, 1044) == 0);
    assert(fpvos_enlarge_width(1408, 1056) == 0);
    assert(fpvos_enlarge_width(1000, 720) == 0);
    assert(fpvos_enlarge_width(1279, 720) == 0);
    assert(fpvos_enlarge_width(1281, 720) == 0);
    assert(fpvos_enlarge_width(959, 720) == 0);
    assert(fpvos_enlarge_width(961, 720) == 0);
    assert(fpvos_enlarge_width(1535, 864) == 0);
    assert(fpvos_enlarge_width(1537, 864) == 0);
}

static void scan_heights(void) {
    for (int h = -4; h <= 2000; h++) {
        for (int w = 0; w <= 2560; w++) one(w, h);
    }
}

static void odd_widths_at_valid_heights(void) {
    static const int hs[] = { 720, 864 };
    for (size_t i = 0; i < sizeof hs / sizeof hs[0]; i++) {
        const int h = hs[i];
        for (int w = 1; w < 4000; w += 2) one(w, h);
    }
}

static void overflow_regression_vectors(void) {
    /* int w*9 and w*3 overflowed with int; UBSan build must fail if width() uses int again. */
    one(INT_MAX, 720);
    one(INT_MIN, 720);
    one(INT_MAX, 864);
    one(INT_MIN, 864);
    one(1280, INT_MAX);
    one(1280, INT_MIN);
    one(-1280, 720);
    one(-960, 720);
    one(-1280, -720);
    assert(fpvos_enlarge_width(720, 720) == 0);
    assert(fpvos_enlarge_width(864, 864) == 0);
}

int main(void) {
    arm_time_limit();
    known_vectors();
    scan_heights();
    odd_widths_at_valid_heights();
    overflow_regression_vectors();
    printf("fpvos_enlarge_width_host_test: ok\n");
    return 0;
}