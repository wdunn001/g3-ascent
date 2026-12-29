/*
 * fpvos_air_host_levels_test.c — power level table, menu parse/offer/chosen (oracle from mW/dBm table).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"

enum { REF_ALL, REF_FINE, REF_PWR400, REF_GT };

/* Same discrete levels as kestrel-air power_levels.h / header comment (mW, dBm, tier). */
static const struct { int mw, dbm, tier; } k_ref_level[] = {
    { 25, 13, REF_ALL },    { 100, 19, REF_ALL },   { 150, 21, REF_FINE },  { 200, 22, REF_ALL },
    { 316, 24, REF_FINE },  { 400, 25, REF_PWR400 }, { 500, 26, REF_ALL },   { 1000, 29, REF_GT },
    { 2000, 32, REF_GT },   { 4000, 35, REF_GT },
};
#define REF_LEVELS ((int)(sizeof k_ref_level / sizeof k_ref_level[0]))

static int ref_offer_cap_mw(const char *model) {
    int gt = strstr(model, "GT Pro") != NULL;
    int can = gt ? 34
                 : strstr(model, "P1 Air") ? 23
                 : strstr(model, "Draco") ? 28
                 : strstr(model, "Ascent Lite+") ? 26
                 : strstr(model, "Ascent Lite")   ? 19
                                                    : 0;
    const int known = can != 0 || strstr(model, "Nexus X5") != NULL;
    if (can == 19) return 100;
    if (can == 23 || !known) return 200;
    if (gt) return 4000;
    return 500;
}

static int ref_known_model(const char *model) {
    const int can =
        strstr(model, "GT Pro") ? 34 : strstr(model, "P1 Air") ? 23 : strstr(model, "Draco") ? 28
        : strstr(model, "Ascent Lite+") ? 26 : strstr(model, "Ascent Lite") ? 19 : 0;
    return can != 0 || strstr(model, "Nexus X5") != NULL;
}

static int ref_offer(const char *model, int fine, int pwr400, fpvos_air_choice *out) {
    const int cap = ref_offer_cap_mw(model);
    const int known = ref_known_model(model);
    int n = 0;
    for (int i = 0; i < REF_LEVELS && k_ref_level[i].mw <= cap; i++) {
        const int tier = k_ref_level[i].tier, mw = k_ref_level[i].mw;
        if ((tier == REF_FINE || (mw == 200 && known)) && !fine) continue;
        if ((tier == REF_PWR400 && !pwr400) || (tier == REF_GT && !fine)) continue;
        out[n++] = (fpvos_air_choice){ mw + (i > 0), mw };
    }
    return n;
}

static void test_level_index(void) {
    for (int i = 0; i < REF_LEVELS; i++) {
        assert(fpvos_air_level(k_ref_level[i].mw) == i);
        if (i > 0) assert(fpvos_air_level(k_ref_level[i].mw + 1) == i);
    }
    static const int bad[] = { 0, 1, 24, 26, 99, 102, 149, 199, 315, 399, 499, 502, 999, 1002, 5000, INT_MAX };
    for (size_t j = 0; j < sizeof bad / sizeof bad[0]; j++) assert(fpvos_air_level(bad[j]) < 0);
}

static void test_parse_menu(void) {
    const int other = 99;
    for (int i = 0; i < REF_LEVELS; i++) {
        char buf[64];
        snprintf(buf, sizeof buf, "Up to %d mW", k_ref_level[i].mw);
        const int want = k_ref_level[i].mw + (i > 0);
        assert(fpvos_air_parse(buf, other) == want);
        snprintf(buf, sizeof buf, "xxx %d mW yyy", k_ref_level[i].mw);
        assert(fpvos_air_parse(buf, other) == want);
    }
    assert(fpvos_air_parse("25 mW", other) == 25);
    assert(fpvos_air_parse("200 mW", other) == 201);
    assert(fpvos_air_parse("Keep current", other) == other);
    assert(fpvos_air_parse("", other) == other);
    assert(fpvos_air_parse("Up to 101 mW", other) == other);
    assert(fpvos_air_parse("Up to 4 W", other) == other);
    assert(fpvos_air_parse("no digits", other) == other);
    assert(fpvos_air_parse("00025 mW", other) == 25);
}

static void test_offer_matrix(void) {
    static const struct {
        const char *model;
        int fine, pwr400;
    } models[] = {
        { "", 0, 0 }, { "", 1, 1 }, { "BETAFPV P1 Air", 0, 0 }, { "BETAFPV P1 Air", 1, 0 },
        { "Ascent Lite", 0, 0 }, { "Ascent Lite", 1, 0 }, { "Ascent Lite+", 0, 0 }, { "Ascent Lite+", 1, 1 },
        { "Ascent GT Pro 4W", 0, 0 }, { "Ascent GT Pro 4W", 1, 1 }, { "Ascent Nexus X5", 1, 0 },
        { "HGLRC Draco A2 Pro Air", 1, 1 }, { "Walksnail new", 1, 0 },
    };
    fpvos_air_choice got[FPVOS_AIR_LEVELS], want[FPVOS_AIR_LEVELS];
    for (size_t m = 0; m < sizeof models / sizeof models[0]; m++) {
        const int ng = fpvos_air_offer(models[m].model, models[m].fine, models[m].pwr400, got);
        const int nw = ref_offer(models[m].model, models[m].fine, models[m].pwr400, want);
        assert(ng == nw);
        assert(!memcmp(got, want, (size_t)ng * sizeof got[0]));
        for (int j = 0; j < ng; j++) {
            assert(fpvos_air_chosen(got, ng, got[j].power) == j);
            if (j > 0) assert(fpvos_air_chosen(got, ng, got[j].power - 1) == j - 1);
            if (j + 1 < ng) assert(fpvos_air_chosen(got, ng, got[j].power + 1) == j);
        }
        if (ng > 0) {
            assert(fpvos_air_chosen(got, ng, got[0].power - 1000) == 0);
            assert(fpvos_air_chosen(got, ng, got[ng - 1].power + 10000) == ng - 1);
        }
    }
}

static void test_note_roundtrip(void) {
    ar8030_air_report r = { .fine_power = 1, .has = AR8030_AIR_PWR400, .videos = 0xau, .p864 = 1 };
    snprintf(r.model, sizeof r.model, "Ascent Lite+");
    char buf[128], model[48];
    int fine, pwr400;
    assert(fpvos_air_note(&r, buf, sizeof buf) == 0);
    fpvos_air_noted(buf, &fine, &pwr400, model, sizeof model);
    assert(fine == 1 && pwr400 == 1 && !strcmp(model, "Ascent Lite+"));
    const uint32_t expect_vid = 0xau | fpvos_video_need(FPVOS_VIDEO_ALL) | fpvos_video_need(FPVOS_VIDEO_864P120);
    assert(strtoul(strchr(buf, '\n') + 1, NULL, 16) == expect_vid);
    r.videos_listed = 1;
    assert(fpvos_air_note(&r, buf, sizeof buf) == 0);
    assert(strtoul(strchr(buf, '\n') + 1, NULL, 16) == 0xau);
    assert(fpvos_air_note(&r, buf, 8) == -1);
    fpvos_air_noted("", &fine, &pwr400, model, sizeof model);
    assert(!fine && !pwr400 && !model[0]);
    fpvos_air_noted("1 0", &fine, &pwr400, model, sizeof model);
    assert(!model[0]);
    fpvos_air_noted("1 0 Ascent Lite\nab\n", &fine, &pwr400, model, sizeof model);
    assert(!strcmp(model, "Ascent Lite"));
    fpvos_air_noted("1 0 longname\r\n", &fine, &pwr400, model, 5);
    assert(!strcmp(model, "long"));
}

static void test_text_encoding(void) {
    char t[80];
    assert(!fpvos_air_text(FPVOS_AIR_SAY_NONE, 0, t, sizeof t) && !t[0]);
    assert(!fpvos_air_text(127, 0, t, sizeof t));
    for (int i = 1; i < REF_LEVELS; i++) {
        const int setting = k_ref_level[i].mw + 1;
        assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, setting, t, sizeof t));
        char expect[64];
        snprintf(expect, sizeof expect, "Air unit: full power, up to %d mW", k_ref_level[i].mw);
        assert(!strcmp(t, expect));
    }
    assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, 25, t, sizeof t) && !strcmp(t, "Air unit: full power, 25 mW"));
    assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, 200, t, sizeof t) && !strcmp(t, "Air unit: full power, 200 mW"));
    assert(!fpvos_air_text(FPVOS_AIR_SAY_NONE, 0, t, 0));
    strcpy(t, "sentinel");
    assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, 200, t, 0));
    assert(!strcmp(t, "sentinel"));
}

static void test_due_timing(void) {
    unsigned tries = 0;
    uint64_t last = 0;
    const uint64_t every = FPVOS_AIR_EVERY_US;
    /* tries==0: no prior attempt, interval not applied (header: only *tries && now-last). */
    assert(fpvos_air_due(&tries, &last, 1000u));
    assert(tries == 1u && last == 1000u);
    assert(!fpvos_air_due(&tries, &last, 1000u));
    assert(!fpvos_air_due(&tries, &last, 1000u + every - 1u));
    assert(fpvos_air_due(&tries, &last, 1000u + every));
    assert(tries == 2u);
    tries = FPVOS_AIR_TRIES;
    assert(!fpvos_air_due(&tries, &last, UINT64_MAX));
    tries = 1;
    last = UINT64_MAX - every / 2u;
    assert(fpvos_air_due(&tries, &last, every / 2u));
}

int main(void) {
    assert(REF_LEVELS == FPVOS_AIR_LEVELS);
    for (int i = 0; i < REF_LEVELS; i++) {
        assert(k_ref_level[i].mw == k_fpvos_air[i].mw);
        assert(k_ref_level[i].dbm == k_fpvos_air[i].dbm);
    }
    test_level_index();
    test_parse_menu();
    test_offer_matrix();
    test_note_roundtrip();
    test_text_encoding();
    test_due_timing();
    puts("fpvos_air_host_levels_test: OK");
    return 0;
}