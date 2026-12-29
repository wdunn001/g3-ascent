/* Shared helpers for ar8030_dsp_rx lane host tests (no I/O except failures). */
#ifndef AR8030_DSP_RX_HARNESS_H
#define AR8030_DSP_RX_HARNESS_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int ar8030_harness_failures;

static void ar8030_harness_fail(const char *file, int line, const char *expr) {
    fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    ar8030_harness_failures++;
}

#define EXPECT(cond)                                                                               \
    do {                                                                                           \
        if (!(cond))                                                                               \
            ar8030_harness_fail(__FILE__, __LINE__, #cond);                                        \
    } while (0)

#define EXPECT_EQ(a, b) EXPECT((a) == (b))

#define EXPECT_NEAR(a, b, eps) EXPECT(fabs((double)(a) - (double)(b)) <= (double)(eps))

/* The same numbers in every run */
static inline uint32_t ar8030_harness_random(void) {
    static uint32_t x = 0x1d872b41u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static inline int ar8030_harness_exit(void) {
    if (ar8030_harness_failures == 0)
        puts("ok");
    return ar8030_harness_failures ? 1 : 0;
}

#endif
