/*
 * fpvos_air_host_levels_test.c — power level table, menu parse/offer/chosen.
 *
 * The menu rows expected follow the comment at fpvos_air_offer(). The levels are kestrel-air's (power_levels.h, not part of
 * this repository): their mW are a pin, their dBm are checked by arithmetic. The parser and the texts are pins too.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"

/* A pin of k_fpvos_air as it is, not a second source for it; test_levels_dbm() checks the dBm on their own */
static const struct { int mw, dbm; } k_ref_level[] = {
    { 25, 13 }, { 100, 19 }, { 150, 21 }, { 200, 22 }, { 316, 24 }, { 400, 25 }, { 500, 26 }, { 1000, 29 }, { 2000, 32 }, { 4000, 35 },
};
#define REF_LEVELS ((int)(sizeof k_ref_level / sizeof k_ref_level[0]))

/* Every level is announced 1 dB below its mW, both rounded: 25 mW are 14 dBm and count as the 13 of docs/architecture.md, 100 mW
 * are 20 and count as an Ascent Lite's 19. So a wrong number in either column shows. */
static void test_levels_dbm(void) {
    for (int i = 0; i < FPVOS_AIR_LEVELS; i++) {
        assert(k_fpvos_air[i].dbm == (int)lround(10.0 * log10(k_fpvos_air[i].mw)) - 1);
        assert(!i || (k_fpvos_air[i].mw > k_fpvos_air[i - 1].mw && k_fpvos_air[i].dbm > k_fpvos_air[i - 1].dbm));
    }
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
    assert(fpvos_air_parse("Up to 5000 mW", other) == other);
    assert(fpvos_air_parse("-25 mW", other) == 25); /* pin current parser behavior: it skips punctuation before digits */
    assert(fpvos_air_parse("no digits", other) == other);
    assert(fpvos_air_parse("00025 mW", other) == 25);
    assert(fpvos_air_parse("00000000000000000000000025 mW", other) == 25);
}

/* Regression: atoi() of a number too long for an int is undefined, and here gave its low 32 bits: 2^32 + 25 was 25 mW,
 * 2^32 + 4000 was up to 4 W */
static void test_parse_long_number(void) {
    static const char *const k[] = {
        "4294967321 mW", "Up to 4294967396 mW", "Up to 4294971296 mW", "2147483647 mW", "2147483648 mW", "18446744073709551641 mW",
        "Up to 99999999999999999999999999999999999999999999 mW", "100000 mW", "250000 mW", "4000000 mW", "40000000 mW",
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) assert(fpvos_air_parse(k[i], 99) == 99);
}

static void test_offer_matrix(void) {
    static const struct {
        const char *model;
        int fine, pwr400;
        const char *expect;
    } models[] = {
        { "", 0, 0, "25=25 101=100 201=200 " },
        { "", 1, 1, "25=25 101=100 151=150 201=200 " },
        { "BETAFPV P1 Air", 0, 0, "25=25 101=100 " },
        { "BETAFPV P1 Air", 1, 0, "25=25 101=100 151=150 201=200 " },
        { "Ascent Lite", 0, 0, "25=25 101=100 " },
        { "Ascent Lite", 1, 0, "25=25 101=100 " },
        { "Ascent Lite+", 0, 0, "25=25 101=100 501=500 " },
        { "Ascent Lite+", 1, 1, "25=25 101=100 151=150 201=200 317=316 401=400 501=500 " },
        { "Ascent GT Pro 4W", 0, 0, "25=25 101=100 501=500 " },
        { "Ascent GT Pro 4W", 1, 1, "25=25 101=100 151=150 201=200 317=316 401=400 501=500 1001=1000 2001=2000 4001=4000 " },
        { "Ascent Nexus X5", 1, 0, "25=25 101=100 151=150 201=200 317=316 501=500 " },
        { "HGLRC Draco A2 Pro Air", 1, 1, "25=25 101=100 151=150 201=200 317=316 401=400 501=500 " },
        { "Walksnail new", 1, 0, "25=25 101=100 151=150 201=200 " },
    };
    fpvos_air_choice got[FPVOS_AIR_LEVELS];
    for (size_t m = 0; m < sizeof models / sizeof models[0]; m++) {
        char text[200];
        int at = 0;
        const int ng = fpvos_air_offer(models[m].model, models[m].fine, models[m].pwr400, got);
        for (int j = 0; j < ng; j++) at += snprintf(text + at, sizeof text - (size_t)at, "%d=%d ", got[j].power, got[j].mw);
        assert(!strcmp(text, models[m].expect));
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
    assert(fpvos_air_chosen(NULL, 0, 200) == -1);
}

static void test_note_roundtrip(void) {
    ar8030_air_report r = { .fine_power = 1, .has = AR8030_AIR_PWR400, .videos = 0xau, .p864 = 1 };
    snprintf(r.model, sizeof r.model, "Ascent Lite+");
    char buf[128], model[48];
    int fine, pwr400;
    assert(fpvos_air_note(&r, buf, sizeof buf) == 0);
    fpvos_air_noted(buf, &fine, &pwr400, model, sizeof model);
    assert(fine == 1 && pwr400 == 1 && !strcmp(model, "Ascent Lite+"));
    /* rows of fpvos_video.h: the two listed (1, 3), those every air unit has (1, 3, 7, 8), and 864p 120 (4) */
    const uint32_t expect_vid = 1u << 1 | 1u << 3 | 1u << 4 | 1u << 7 | 1u << 8;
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
    const uint64_t every = 3000000u; /* a pin */
    /* tries==0: no prior attempt, interval not applied (header: only *tries && now-last). */
    assert(fpvos_air_due(&tries, &last, 1000u));
    assert(tries == 1u && last == 1000u);
    assert(!fpvos_air_due(&tries, &last, 1000u));
    assert(!fpvos_air_due(&tries, &last, 1000u + every - 1u));
    assert(fpvos_air_due(&tries, &last, 1000u + every));
    assert(tries == 2u);
    tries = 3u; /* docs/architecture.md: 3 times at most */
    assert(!fpvos_air_due(&tries, &last, UINT64_MAX));
    tries = 1;
    last = UINT64_MAX - every / 2u;
    assert(fpvos_air_due(&tries, &last, every / 2u));
    tries = 1;
    last = UINT64_MAX - 10u;
    assert(!fpvos_air_due(&tries, &last, 5u));
}

int main(void) {
    assert(REF_LEVELS == FPVOS_AIR_LEVELS);
    for (int i = 0; i < REF_LEVELS; i++) {
        assert(k_ref_level[i].mw == k_fpvos_air[i].mw);
        assert(k_ref_level[i].dbm == k_fpvos_air[i].dbm);
    }
    test_levels_dbm();
    test_level_index();
    test_parse_menu();
    test_parse_long_number();
    test_offer_matrix();
    test_note_roundtrip();
    test_text_encoding();
    test_due_timing();
    puts("fpvos_air_host_levels_test: OK");
    return 0;
}
