/*
 * fpvos_air_host_clamp_test.c — fit/sends/most clamping across supported models.
 *
 * The most of each model and the GT Pro's 2 dB less are as docs/architecture.md gives them. The settings sent, unknown names
 * and late model names pin the current behaviour.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"

static const int k_settings[] = {
    25, 100, 101, 150, 151, 200, 201, 316, 317, 400, 401, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001,
};

static void test_sends_all_models(void) {
    static const struct {
        const char *model;
        int expected[sizeof k_settings / sizeof k_settings[0]];
    } k[] = {
        { "BETAFPV P1 Air", { 25, 100, 101, 150, 151, 200, 201, 200, 201, 200, 201, 200, 201, 200, 201, 200, 201, 200, 201 } },
        { "Ascent Lite", { 25, 100, 101, 100, 101, 100, 101, 100, 101, 100, 101, 100, 101, 100, 101, 100, 101, 100, 101 } },
        { "Ascent Lite+", { 25, 100, 101, 150, 151, 200, 201, 316, 317, 400, 401, 500, 501, 500, 501, 500, 501, 500, 501 } },
        { "HGLRC Draco A2 Pro Air", { 25, 100, 101, 150, 151, 200, 201, 316, 317, 400, 401, 500, 501, 500, 501, 500, 501, 500, 501 } },
        { "Ascent GT Pro 4W", { 25, 100, 101, 150, 151, 200, 201, 316, 317, 400, 401, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001 } },
        { "Ascent Nexus X5", { 25, 100, 101, 150, 151, 200, 201, 316, 317, 400, 401, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001 } },
        { "brand new vtx", { 25, 100, 101, 150, 151, 200, 201, 316, 317, 400, 401, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001 } },
    };
    fpvos_air a;
    memset(&a, 0, sizeof a);
    for (size_t m = 0; m < sizeof k / sizeof k[0]; m++) {
        ar8030_air_report r = { .models = 1u };
        snprintf(r.model, sizeof r.model, "%s", k[m].model);
        for (size_t i = 0; i < sizeof k_settings / sizeof k_settings[0]; i++) {
            r.power = (uint16_t)k_settings[i];
            assert(fpvos_air_sends(&a, &r) == k[m].expected[i]);
        }
        /* same model counter as session: no clamp until model text is re-announced */
        r.models = a.models;
        r.power = 501;
        assert(fpvos_air_sends(&a, &r) == 501);
    }
}

static void test_most_all_models(void) {
    static const int k_up_settings[] = { 101, 201, 501, 1001, 2001, 4001 };
    static const int k_stale_expected[] = { 19, 22, 26, 29, 32, 35 };
    static const struct {
        const char *model;
        int expected[sizeof k_up_settings / sizeof k_up_settings[0]];
    } k[] = {
        { "BETAFPV P1 Air", { 19, 22, 23, 23, 23, 23 } },
        { "Ascent Lite", { 19, 19, 19, 19, 19, 19 } },
        { "Ascent Lite+", { 19, 22, 26, 26, 26, 26 } },
        { "HGLRC Draco A2 Pro Air", { 19, 22, 26, 28, 28, 28 } },
        { "Ascent GT Pro 4W", { 17, 20, 24, 27, 30, 33 } },
        { "Ascent Nexus X5", { 19, 22, 26, 29, 32, 35 } },
        { "Something new", { 19, 22, 26, 29, 32, 35 } },
    };
    fpvos_air a;
    memset(&a, 0, sizeof a);
    for (size_t m = 0; m < sizeof k / sizeof k[0]; m++) {
        for (size_t s = 0; s < sizeof k_up_settings / sizeof k_up_settings[0]; s++) {
            const int setting = k_up_settings[s];
            const fpvos_air_want want = { setting, 1 };
            ar8030_air_report r = { .low_power = 0, .power = (uint16_t)setting, .models = 5u };
            snprintf(r.model, sizeof r.model, "%s", k[m].model);
            a.models = 5u;
            assert(fpvos_air_most(&a, &want, &r) == k_stale_expected[s]);
            r.models = 6u;
            assert(fpvos_air_most(&a, &want, &r) == k[m].expected[s]);
            r.low_power = 1;
            assert(!fpvos_air_most(&a, &want, &r));
            r.low_power = 0;
            r.power = 25;
            assert(!fpvos_air_most(&a, &want, &r));
        }
    }
}

static void test_fit_paths(void) {
    fpvos_air a;
    ar8030_air_report r;
    memset(&a, 0, sizeof a);
    memset(&r, 0, sizeof r);
    assert(fpvos_air_fit(25, &a, &r) == 25);
    assert(fpvos_air_fit(200, &a, &r) == 200);
    assert(!fpvos_air_fit(151, &a, &r));
    r.versions = 1u;
    assert(fpvos_air_fit(150, &a, &r) == 100);
    assert(fpvos_air_fit(151, &a, &r) == 101);
    assert(fpvos_air_fit(317, &a, &r) == 101);
    r.fine_power = 1;
    assert(fpvos_air_fit(150, &a, &r) == 150);
    assert(fpvos_air_fit(317, &a, &r) == 317);
    assert(!fpvos_air_fit(401, &a, &r));
    r.infos = 1u;
    assert(fpvos_air_fit(400, &a, &r) == 316);
    assert(fpvos_air_fit(401, &a, &r) == 317);
    r.has = AR8030_AIR_PWR400;
    assert(fpvos_air_fit(400, &a, &r) == 400);
    r.models = 0;
    assert(!fpvos_air_fit(4001, &a, &r));
    r.models = 1;
    snprintf(r.model, sizeof r.model, "Ascent Lite+");
    assert(fpvos_air_fit(4001, &a, &r) == 501);
    snprintf(r.model, sizeof r.model, "Ascent GT Pro 4W");
    assert(fpvos_air_fit(4001, &a, &r) == 4001);
    r.versions = 0;
    a.versions = 0;
    r.fine_power = 1;
    assert(!fpvos_air_fit(151, &a, &r));
    r.versions = 1;
    assert(fpvos_air_fit(151, &a, &r) == 151);
}

/* What each model is asked for, by what it has said it has (the comments at k_fpvos_air and fpvos_air_fit()): the setting, or the
 * next lower level it has. 1 W and more only the GT Pro has. 201 is left out where the finer levels are missing. */
static void test_fit_all_models(void) {
    static const int asked[] = { 25, 100, 101, 150, 151, 316, 317, 400, 401, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001 };
    enum { N = sizeof asked / sizeof asked[0] };
    static const struct {
        int gt, fine, pwr400;
        int expected[N];
    } k[] = {
        { 0, 0, 0, { 25, 100, 101, 100, 101, 200, 101, 200, 101, 500, 501, 500, 501, 500, 501, 500, 501 } },
        { 0, 1, 0, { 25, 100, 101, 150, 151, 316, 317, 316, 317, 500, 501, 500, 501, 500, 501, 500, 501 } },
        { 0, 1, 1, { 25, 100, 101, 150, 151, 316, 317, 400, 401, 500, 501, 500, 501, 500, 501, 500, 501 } },
        { 1, 0, 0, { 25, 100, 101, 100, 101, 200, 101, 200, 101, 500, 501, 500, 501, 500, 501, 500, 501 } },
        { 1, 1, 0, { 25, 100, 101, 150, 151, 316, 317, 316, 317, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001 } },
        { 1, 1, 1, { 25, 100, 101, 150, 151, 316, 317, 400, 401, 500, 501, 1000, 1001, 2000, 2001, 4000, 4001 } },
    };
    static const struct { const char *name; int gt; } models[] = {
        { "BETAFPV P1 Air", 0 }, { "Ascent Lite", 0 }, { "Ascent Lite+", 0 }, { "HGLRC Draco A2 Pro Air", 0 }, { "Ascent Nexus X5", 0 },
        { "Something new", 0 }, { "Ascent GT Pro 4W", 1 },
    };
    for (size_t m = 0; m < sizeof models / sizeof models[0]; m++) {
        for (size_t row = 0; row < sizeof k / sizeof k[0]; row++) {
            if (k[row].gt != models[m].gt) continue;
            fpvos_air a = { .models = UINT32_MAX, .infos = UINT32_MAX, .versions = UINT32_MAX };
            ar8030_air_report r = { .fine_power = (int8_t)k[row].fine, .has = k[row].pwr400 ? AR8030_AIR_PWR400 : 0u }; /* its counts have wrapped to 0 */
            snprintf(r.model, sizeof r.model, "%s", models[m].name);
            for (int i = 0; i < N; i++) assert(fpvos_air_fit(asked[i], &a, &r) == k[row].expected[i]);
        }
    }
}

static void test_chosen_cross_model_cases(void) {
    fpvos_air_choice c[FPVOS_AIR_LEVELS];
    const int n = fpvos_air_offer("Ascent Lite", 1, 0, c);
    assert(n == 2);
    assert(fpvos_air_chosen(c, n, 501) == 1);
    assert(fpvos_air_chosen(c, n, 150) == 1); /* not a menu code: nearest lower offered row */
    const int n2 = fpvos_air_offer("BETAFPV P1 Air", 1, 0, c);
    assert(fpvos_air_chosen(c, n2, 317) == 3);
}

int main(void) {
    test_sends_all_models();
    test_most_all_models();
    test_fit_paths();
    test_fit_all_models();
    test_chosen_cross_model_cases();
    puts("fpvos_air_host_clamp_test: OK");
    return 0;
}
