/*
 * fpvos_air_host_power_test.c — fpvos_air_power / fpvos_air_step edges.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"

/* Written out, so that a changed constant shows. docs/architecture.md: asked 3 times at most, hot until under 87 C, 13 dBm
 * (25 mW) is low power. 88 C is in the header's comment alone; 80 C and the 3 s between asks only pin what the code does. */
#define TRIES    3
#define HOT_C    87
#define WARM_C   88
#define COOL_C   80
#define LEAST_MW 25
#define US       3000000u

static int run(fpvos_air *a, fpvos_air_want want, ar8030_air_report *r, int linked, uint64_t now, int *say, int *value) {
    return fpvos_air_step(a, &want, r, linked, now, say, value);
}

static void test_unlinked_clears(void) {
    fpvos_air a = { .heard = 1, .power_tries = 2u, .low_tries = 1u, .count = 3u, .models = 4u };
    ar8030_air_report r = { .count = 9u, .models = 1u, .infos = 2u, .versions = 3u, .temp_c = 50 };
    int say = -1, value = -1;
    const fpvos_air_want want = { 201, 1 };
    assert(!run(&a, want, &r, 0, 1000u, &say, &value));
    assert(!a.heard && a.power_tries == 0u && a.low_tries == 0u);
    assert(a.count == 9u && a.models == 1u && a.infos == 2u && a.versions == 3u);
    assert(say == FPVOS_AIR_SAY_NONE && !value);
}

static void test_stale_before_heard(void) {
    fpvos_air a = { .count = 5u };
    ar8030_air_report r = { .count = 5u, .temp_c = 50, .low_power = 0, .power = 25, .low_setting = 1 };
    int say, value;
    const fpvos_air_want want = { 200, 1 };
    assert(!run(&a, want, &r, 1, 2000u, &say, &value));
    assert(!a.heard);
    r.count = 6u;
    assert(run(&a, want, &r, 1, 2000u + US, &say, &value) == FPVOS_AIR_ASK_POWER);
    assert(a.heard == 1);
}

static void test_power_ask_cap(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 50, .low_power = 1, .low_setting = 1, .power = 25,
    };
    const fpvos_air_want want = { 200, 1 };
    int say, value, n_ask = 0;
    uint64_t now = US;
    for (int i = 0; i < 12; i++) {
        r.count += (uint64_t)(i > 0);
        const int ask = run(&a, want, &r, 1, now, &say, &value);
        n_ask += ask == FPVOS_AIR_ASK_POWER;
        assert(!(ask & ~FPVOS_AIR_ASK_POWER));
        now += US / 2u;
    }
    assert(n_ask == (int)TRIES);
    now += US;
    r.count++;
    assert(run(&a, want, &r, 1, now, &say, &value) == 0);
}

static void test_bench_want_no_power_ask(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = { .count = 1u, .temp_c = 50, .low_power = 1, .low_setting = 1, .power = 200 };
    const fpvos_air_want want = { 0, 1 };
    int say, value;
    uint64_t now = US;
    r.count = 2u;
    assert(!run(&a, want, &r, 1, now, &say, &value));
    now += US * 4u;
    r.count = 3u;
    assert(!run(&a, want, &r, 1, now, &say, &value));
}

static void test_low_setting_unknown_grace(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 50, .low_power = 1, .low_setting = -1, .power = 25,
    };
    const fpvos_air_want off = { 200, 0 };
    int say, value;
    uint64_t t0 = 10u * US;
    r.count = 2u;
    {
        const int ret = run(&a, off, &r, 1, t0, &say, &value);
        assert(!(ret & FPVOS_AIR_ASK_LOW)); /* unknown low_setting: no ASK_LOW (power may still be asked) */
        assert(say == FPVOS_AIR_SAY_NONE);
    }
    r.count = 3u;
    assert(!run(&a, off, &r, 1, t0 + US - 1u, &say, &value));
    r.count = 4u;
    run(&a, off, &r, 1, t0 + US, &say, &value); /* grace is strictly < the 3 s */
    assert(say == FPVOS_AIR_SAY_LOW);
    r.low_setting = 1;
    r.count = 5u;
    assert((run(&a, off, &r, 1, t0 + 2u * US, &say, &value) & FPVOS_AIR_ASK_LOW) == FPVOS_AIR_ASK_LOW);
}

static void test_hot_low_setting(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 90, .low_power = 1, .low_setting = 0, .power = 25,
    };
    const fpvos_air_want off = { 200, 0 };
    int say, value;
    r.count = 2u;
    uint64_t now = 50u * US;
    assert(run(&a, off, &r, 1, now, &say, &value) == FPVOS_AIR_ASK_POWER);
    assert(say == FPVOS_AIR_SAY_HOT && value == 90);
    r.count = 3u;
    now += US;
    assert(run(&a, off, &r, 1, now, &say, &value) == FPVOS_AIR_ASK_POWER);
    assert(say == FPVOS_AIR_SAY_NONE); /* already told HOT */
    r.temp_c = HOT_C - 1;
    r.count = 4u;
    now += US;
    assert(run(&a, off, &r, 1, now, &say, &value) == FPVOS_AIR_ASK_POWER);
    assert(say == FPVOS_AIR_SAY_NONE);
}

static void test_warm_thresholds(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = WARM_C, .low_power = 1, .low_setting = 1, .power = 200,
    };
    const fpvos_air_want on = { 200, 1 };
    int say, value;
    uint64_t now = 100u * US;
    r.count = 2u;
    run(&a, on, &r, 1, now, &say, &value);
    assert(say == FPVOS_AIR_SAY_LOW);
    r.count = 3u;
    now += US;
    run(&a, on, &r, 1, now, &say, &value);
    assert(say == FPVOS_AIR_SAY_WARM && value == WARM_C);
    r.temp_c = COOL_C - 1;
    for (int i = 0; i < 4; i++) {
        r.count++;
        now += US;
        run(&a, on, &r, 1, now, &say, &value);
    }
    r.temp_c = WARM_C + 2;
    r.count++;
    now += US;
    run(&a, on, &r, 1, now, &say, &value);
    assert(say == FPVOS_AIR_SAY_WARM);
}

/* From 88 C it says that it is hot, at 87 not yet */
static void test_warm_edge(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = { .count = 2u, .temp_c = 87, .low_power = 1, .low_setting = 1, .power = 200 };
    const fpvos_air_want on = { 200, 1 };
    int say, value;
    run(&a, on, &r, 1, US, &say, &value);
    assert(say == FPVOS_AIR_SAY_LOW);
    for (unsigned i = 2u; i < 6u; i++) {
        r.count++;
        run(&a, on, &r, 1, i * (uint64_t)US, &say, &value);
        assert(say == FPVOS_AIR_SAY_NONE);
    }
    r.temp_c = 88;
    r.count++;
    run(&a, on, &r, 1, 6u * (uint64_t)US, &say, &value);
    assert(say == FPVOS_AIR_SAY_WARM && value == 88);
}

/* Full power after low power is worth saying from the first level above 25 mW on, which is low power itself */
static void test_full_said_above_least(void) {
    static const struct { int power, said; } k[] = { { 25, 0 }, { 100, 1 }, { 101, 1 }, { 200, 1 } };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        fpvos_air a;
        memset(&a, 0, sizeof a);
        ar8030_air_report r = { .count = 2u, .temp_c = 50, .low_power = 1, .low_setting = 1, .power = (uint16_t)k[i].power };
        const fpvos_air_want on = { k[i].power, 1 };
        int say, value;
        run(&a, on, &r, 1, US, &say, &value);
        assert(say == FPVOS_AIR_SAY_LOW);
        r.low_power = 0;
        r.count++;
        run(&a, on, &r, 1, 2u * (uint64_t)US, &say, &value);
        assert(say == (k[i].said ? FPVOS_AIR_SAY_FULL : FPVOS_AIR_SAY_NONE) && value == (k[i].said ? k[i].power : 0));
    }
}

static void test_no_temp_skips_warm(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = AR8030_NO_TEMP, .low_power = 1, .low_setting = 1, .power = 200, .camera_off = 1,
    };
    const fpvos_air_want on = { 200, 1 };
    int say, value;
    r.count = 2u;
    run(&a, on, &r, 1, US, &say, &value);
    assert(say == FPVOS_AIR_SAY_LOW);
    r.count = 3u;
    run(&a, on, &r, 1, 2u * US, &say, &value);
    assert(say == FPVOS_AIR_SAY_NONE);
    assert(say != FPVOS_AIR_SAY_CAMERA);
    assert(!a.camera);
    r.temp_c = 95;
    r.count = 4u;
    run(&a, on, &r, 1, 3u * US, &say, &value);
    assert(say == FPVOS_AIR_SAY_CAMERA);
}

static void test_full_say_suppressed(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 50, .low_power = 0, .low_setting = 0, .power = LEAST_MW,
    };
    snprintf(r.model, sizeof r.model, "BETAFPV P1 Air");
    const fpvos_air_want on = { LEAST_MW, 0 };
    int say, value;
    r.count = 2u;
    assert(run(&a, on, &r, 1, US, &say, &value) == 0);
    assert(say == FPVOS_AIR_SAY_NONE); /* first full at <= LEAST_MW */
    r.power = 200;
    r.count = 3u;
    assert(run(&a, on, &r, 1, 2u * US, &say, &value) == FPVOS_AIR_ASK_POWER);
    r.power = LEAST_MW;
    r.low_power = 1;
    r.low_setting = 1;
    r.count = 4u;
    run(&a, on, &r, 1, 3u * US, &say, &value);
    assert(say == FPVOS_AIR_SAY_LOW);
    r.low_power = 0;
    r.count = 5u;
    run(&a, on, &r, 1, 4u * US, &say, &value);
    assert(say == FPVOS_AIR_SAY_NONE); /* FULL at <= LEAST_MW stays suppressed after LOW */
}

static void test_low_power_unknown_reports_only_asks(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 50, .low_power = -1, .low_setting = 0, .power = 25,
    };
    const fpvos_air_want want = { 200, 1 };
    int say = -1, value = -1;
    r.count = 2u;
    assert(run(&a, want, &r, 1, US, &say, &value) == (FPVOS_AIR_ASK_POWER | FPVOS_AIR_ASK_LOW));
    assert(say == FPVOS_AIR_SAY_NONE && value == 0);
}

static void test_low_ask_cap(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 50, .low_power = 1, .low_setting = 0, .power = 200,
    };
    const fpvos_air_want want = { 200, 1 };
    int say, value, asks = 0;
    uint64_t now = US;
    for (int i = 0; i < 12; i++) {
        r.count += (uint64_t)(i > 0);
        const int ask = run(&a, want, &r, 1, now, &say, &value);
        asks += ask == FPVOS_AIR_ASK_LOW;
        assert(!(ask & ~FPVOS_AIR_ASK_LOW));
        now += US / 2u;
    }
    assert(asks == (int)TRIES);
    now += US;
    r.count++;
    assert(run(&a, want, &r, 1, now, &say, &value) == 0);
}

static void test_tries_reset_on_want_change(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = 50, .low_power = 1, .low_setting = 1, .power = 25,
    };
    const fpvos_air_want w200 = { 200, 1 }, w100 = { 100, 1 }, w100_low0 = { 100, 0 };
    int say, value;
    r.count = 2u;
    assert(run(&a, w200, &r, 1, US, &say, &value) == FPVOS_AIR_ASK_POWER);
    r.count = 3u;
    assert(run(&a, w200, &r, 1, US + 1u, &say, &value) == 0);
    r.count = 4u;
    assert(run(&a, w100, &r, 1, US + 2u, &say, &value) == FPVOS_AIR_ASK_POWER);

    r.power = 100;
    r.low_setting = 0;
    r.count = 5u;
    assert(run(&a, w100, &r, 1, 2u * US, &say, &value) == FPVOS_AIR_ASK_LOW);
    r.count = 6u;
    assert(run(&a, w100, &r, 1, 2u * US + 1u, &say, &value) == 0);
    r.count = 7u;
    assert(run(&a, w100_low0, &r, 1, 2u * US + 2u, &say, &value) == 0);
    r.count = 8u;
    assert(run(&a, w100, &r, 1, 2u * US + 3u, &say, &value) == FPVOS_AIR_ASK_LOW);
}

static void test_hot_and_cool_edges(void) {
    fpvos_air a;
    memset(&a, 0, sizeof a);
    ar8030_air_report r = {
        .count = 1u, .temp_c = HOT_C - 1, .low_power = 1, .low_setting = 0, .power = 25,
    };
    const fpvos_air_want off = { 200, 0 };
    int say, value;
    uint64_t now = 40u * US;

    r.count = 2u;
    assert(run(&a, off, &r, 1, now, &say, &value) == FPVOS_AIR_ASK_POWER);
    assert(say == FPVOS_AIR_SAY_NONE);
    r.temp_c = HOT_C;
    r.count = 3u;
    now += US;
    assert(run(&a, off, &r, 1, now, &say, &value) == FPVOS_AIR_ASK_POWER);
    assert(say == FPVOS_AIR_SAY_HOT && value == HOT_C);

    memset(&a, 0, sizeof a);
    r = (ar8030_air_report){ .count = 1u, .temp_c = WARM_C, .low_power = 1, .low_setting = 1, .power = 200 };
    const fpvos_air_want on = { 200, 1 };
    now = 80u * US;
    r.count = 2u;
    assert(run(&a, on, &r, 1, now, &say, &value) == 0);
    assert(say == FPVOS_AIR_SAY_LOW);
    r.count = 3u;
    now += US;
    assert(run(&a, on, &r, 1, now, &say, &value) == 0);
    assert(say == FPVOS_AIR_SAY_WARM);
    r.temp_c = COOL_C;
    r.count = 4u;
    now += US;
    assert(run(&a, on, &r, 1, now, &say, &value) == 0);
    assert(say == FPVOS_AIR_SAY_NONE);
    r.temp_c = WARM_C + 1;
    r.count = 5u;
    now += US;
    assert(run(&a, on, &r, 1, now, &say, &value) == 0);
    assert(say == FPVOS_AIR_SAY_NONE);
    r.temp_c = COOL_C - 1;
    r.count = 6u;
    now += US;
    assert(run(&a, on, &r, 1, now, &say, &value) == 0);
    r.temp_c = WARM_C + 1;
    r.count = 7u;
    now += US;
    assert(run(&a, on, &r, 1, now, &say, &value) == 0);
    assert(say == FPVOS_AIR_SAY_WARM);
}

int main(void) {
    test_unlinked_clears();
    test_stale_before_heard();
    test_power_ask_cap();
    test_bench_want_no_power_ask();
    test_low_setting_unknown_grace();
    test_hot_low_setting();
    test_warm_thresholds();
    test_warm_edge();
    test_full_said_above_least();
    test_no_temp_skips_warm();
    test_full_say_suppressed();
    test_low_power_unknown_reports_only_asks();
    test_low_ask_cap();
    test_tries_reset_on_want_change();
    test_hot_and_cool_edges();
    puts("fpvos_air_host_power_test: OK");
    return 0;
}
