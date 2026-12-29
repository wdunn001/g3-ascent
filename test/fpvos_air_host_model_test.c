/*
 * fpvos_air_host_model_test.c — model detection and full-power threshold.
 *
 * Caps come from docs/architecture.md; string matching precedence and unknown-name behavior are pinned from current code.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "fpvos_air.h"

static void test_can_strings(void) {
    static const struct {
        const char *model;
        int can;
        int gt;
    } k[] = {
        { "", 0, 0 },
        { "Unknown vtx", 0, 0 },
        { "Ascent Nexus X5", 0, 0 },
        { "BETAFPV P1 Air", 23, 0 },
        { "DJI O4 Air Unit (not P1)", 0, 0 },
        { "prefix P1 Air suffix", 23, 0 },
        { "HGLRC Draco A2 Pro Air", 28, 0 },
        { "Ascent Lite", 19, 0 },
        { "Ascent Lite+", 26, 0 },
        { "Ascent GT Pro 4W", 34, 1 },
        /* strstr order in fpvos_air_can: GT Pro, then P1, Draco, Ascent Lite+, Ascent Lite */
        { "Ascent Lite+ but not GT Pro", 34, 1 },
        { "Ascent Lite+ Extra", 26, 0 },
        { "Not Ascent Lite+ still Ascent Lite", 26, 0 },
        { "GT Pro without Ascent", 34, 1 },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        int gt = -1, can = fpvos_air_can(k[i].model, &gt);
        assert(can == k[i].can && gt == k[i].gt);
    }
}

static void test_full_power_gate(void) {
    ar8030_air_report r = { .low_power = 0 };
    static const struct {
        const char *model;
        float threshold;
    } models[] = {
        { "Ascent Lite", 16.0f },
        { "BETAFPV P1 Air", 20.0f },
        { "Ascent Lite+", 20.0f },
        { "HGLRC Draco A2 Pro Air", 20.0f },
        { "Ascent GT Pro 4W", 20.0f },
    };
    for (size_t i = 0; i < sizeof models / sizeof models[0]; i++) {
        snprintf(r.model, sizeof r.model, "%s", models[i].model);
        r.dbm = models[i].threshold - 0.1f;
        assert(!fpvos_air_full(&r));
        r.dbm = models[i].threshold;
        assert(!fpvos_air_full(&r));
        r.dbm = models[i].threshold + 0.05f;
        assert(fpvos_air_full(&r));
        r.low_power = 1;
        assert(!fpvos_air_full(&r));
        r.low_power = 0;
    }
    /* unknown model: 20 dBm threshold */
    snprintf(r.model, sizeof r.model, "mystery");
    r.dbm = 20.0f;
    assert(!fpvos_air_full(&r));
    r.dbm = 20.01f;
    assert(fpvos_air_full(&r));
}

static void test_camera_gone_edges(void) {
    ar8030_air_report r = { .encoder = 0, .paused = 0, .camera_off = 0 };
    assert(fpvos_air_camera_gone(&r));
    r.encoder = 1;
    assert(!fpvos_air_camera_gone(&r));
    r.encoder = 0;
    r.paused = 1;
    assert(!fpvos_air_camera_gone(&r));
    r.paused = 0;
    r.camera_off = 1;
    assert(!fpvos_air_camera_gone(&r));
    r.camera_off = -1;
    assert(fpvos_air_camera_gone(&r));
    r.camera_off = 0;
    r.encoder = -1;
    assert(!fpvos_air_camera_gone(&r));
}

int main(void) {
    test_can_strings();
    test_full_power_gate();
    test_camera_gone_edges();
    puts("fpvos_air_host_model_test: OK");
    return 0;
}