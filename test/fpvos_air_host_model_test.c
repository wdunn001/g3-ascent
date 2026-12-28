/*
 * fpvos_air_host_model_test.c — model detection and full-power threshold (header oracle).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"

/* kestrel-air model_max_dbm (2026-12-26), from docs/ascent-lite.md and fpvos_air.h comments */
static int ref_max_dbm(const char *model, int *gt_out) {
    const int gt = strstr(model, "GT Pro") != NULL;
    int can;
    if (gt)
        can = 34;
    else if (strstr(model, "P1 Air"))
        can = 23;
    else if (strstr(model, "Draco"))
        can = 28;
    else if (strstr(model, "Ascent Lite+"))
        can = 26;
    else if (strstr(model, "Ascent Lite"))
        can = 19;
    else
        can = 0;
    *gt_out = gt;
    return can;
}

static float ref_full_threshold_dbm(int can) {
    if (can > 0 && can <= 20) return (float)can - 3.0f;
    return 20.0f;
}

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
        int rg, rc = ref_max_dbm(k[i].model, &rg);
        assert(can == k[i].can && gt == k[i].gt);
        assert(can == rc && gt == rg);
    }
}

static void test_full_power_gate(void) {
    ar8030_air_report r = { .low_power = 0, .dbm = 0.0f };
    static const char *const models[] = {
        "Ascent Lite", "BETAFPV P1 Air", "Ascent Lite+", "HGLRC Draco A2 Pro Air", "Ascent GT Pro 4W",
    };
    for (size_t i = 0; i < sizeof models / sizeof models[0]; i++) {
        int gt, can = fpvos_air_can(models[i], &gt);
        const float thr = ref_full_threshold_dbm(can);
        (void)gt;
        snprintf(r.model, sizeof r.model, "%s", models[i]);
        r.dbm = thr - 0.1f;
        assert(!fpvos_air_full(&r));
        r.dbm = thr + 0.05f;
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