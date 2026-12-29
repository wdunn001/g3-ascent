/*
 * fpvos_air_host_clamp_test.c — fit, sends, and most(): clamp every model x menu level (oracle from mW/dBm caps).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"

static const struct { int mw, dbm; } k_ref[] = {
    { 25, 13 }, { 100, 19 }, { 150, 21 }, { 200, 22 }, { 316, 24 }, { 400, 25 },
    { 500, 26 }, { 1000, 29 }, { 2000, 32 }, { 4000, 35 },
};
#define REF_N ((int)(sizeof k_ref / sizeof k_ref[0]))

static int ref_row(int setting) {
    for (int i = 0; i < REF_N; i++)
        if (setting == k_ref[i].mw || (i > 0 && setting == k_ref[i].mw + 1)) return i;
    return -1;
}

static int ref_model_cap(const char *model, int *gt) {
    *gt = strstr(model, "GT Pro") != NULL;
    if (*gt) return 34;
    if (strstr(model, "P1 Air")) return 23;
    if (strstr(model, "Draco")) return 28;
    if (strstr(model, "Ascent Lite+")) return 26;
    if (strstr(model, "Ascent Lite")) return 19;
    return 0;
}

/* Displayed mW when the unit reports `setting` but cannot reach that tier (not GT). */
static int ref_sends_clamp(int cap_dbm, int gt, int setting) {
    if (gt || cap_dbm <= 0) return setting;
    const int row = ref_row(setting);
    if (row < 0) return setting;
    const int up_to = setting != k_ref[row].mw;
    if (k_ref[row].dbm <= cap_dbm) return setting;
    int i = row;
    while (i > 0 && k_ref[i].dbm > cap_dbm) i--;
    return k_ref[i].mw + up_to;
}

/* Modem dBm ceiling for an "up to" setting once model is known; 0 if fixed bench level or no ask. */
static int ref_most_dbm(int cap_dbm, int gt, int setting) {
    const int row = ref_row(setting);
    if (row <= 0 || setting == k_ref[row].mw) return 0;
    const int level = k_ref[row].dbm;
    if (gt) return level - 2;
    if (cap_dbm > 0 && cap_dbm < level) return cap_dbm;
    return level;
}

static void test_sends_all_models(void) {
    static const char *const models[] = {
        "BETAFPV P1 Air", "Ascent Lite", "Ascent Lite+", "HGLRC Draco A2 Pro Air", "Ascent GT Pro 4W",
        "Ascent Nexus X5", "brand new vtx",
    };
    fpvos_air a;
    memset(&a, 0, sizeof a);
    a.models = 0;
    for (size_t m = 0; m < sizeof models / sizeof models[0]; m++) {
        ar8030_air_report r = { .models = 1u };
        int gt;
        const int cap = ref_model_cap(models[m], &gt);
        snprintf(r.model, sizeof r.model, "%s", models[m]);
        for (int i = 0; i < REF_N; i++) {
            const int fixed = k_ref[i].mw;
            const int up = i > 0 ? k_ref[i].mw + 1 : fixed;
            for (int pass = 0; pass < 2; pass++) {
                const int setting = pass ? up : fixed;
                if (ref_row(setting) < 0) continue;
                r.power = (uint16_t)setting;
                const int expect = ref_sends_clamp(cap, gt, setting);
                assert(fpvos_air_sends(&a, &r) == expect);
            }
        }
        /* same model counter as session: no clamp until re-named */
        r.models = a.models;
        r.power = 501;
        assert(fpvos_air_sends(&a, &r) == 501);
    }
}

static void test_most_all_models(void) {
    static const struct { const char *model; int cap; int gt; } models[] = {
        { "BETAFPV P1 Air", 23, 0 }, { "Ascent Lite", 19, 0 }, { "Ascent Lite+", 26, 0 },
        { "HGLRC Draco A2 Pro Air", 28, 0 }, { "Ascent GT Pro 4W", 34, 1 }, { "Ascent Nexus X5", 0, 0 },
        { "Something new", 0, 0 },
    };
    static const int up_settings[] = { 101, 201, 501, 1001, 2001, 4001 };
    fpvos_air a;
    memset(&a, 0, sizeof a);
    for (size_t m = 0; m < sizeof models / sizeof models[0]; m++) {
        for (size_t s = 0; s < sizeof up_settings / sizeof up_settings[0]; s++) {
            const int setting = up_settings[s];
            if (ref_row(setting) < 0) continue;
            const fpvos_air_want want = { setting, 1 };
            ar8030_air_report r = { .low_power = 0, .power = (uint16_t)setting, .models = 5u };
            snprintf(r.model, sizeof r.model, "%s", models[m].model);
            a.models = 5u;
            /* Model withheld until r->models changes; fpvos_air_can("", &gt) never sets gt. */
            const int stale = ref_most_dbm(0, 0, setting);
            assert(fpvos_air_most(&a, &want, &r) == stale);
            r.models = 6u;
            const int expect = ref_most_dbm(models[m].cap, models[m].gt, setting);
            assert(fpvos_air_most(&a, &want, &r) == expect);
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

static void test_chosen_regressions(void) {
    fpvos_air_choice c[FPVOS_AIR_LEVELS];
    const int n = fpvos_air_offer("Ascent Lite", 1, 0, c);
    assert(n == 2);
    assert(fpvos_air_chosen(c, n, 501) == 1);
    assert(fpvos_air_chosen(c, n, 150) == 1); /* not a menu code: the next lower offered row */
    const int n2 = fpvos_air_offer("BETAFPV P1 Air", 1, 0, c);
    assert(fpvos_air_chosen(c, n2, 317) == 3);
}

int main(void) {
    test_sends_all_models();
    test_most_all_models();
    test_fit_paths();
    test_chosen_regressions();
    puts("fpvos_air_host_clamp_test: OK");
    return 0;
}