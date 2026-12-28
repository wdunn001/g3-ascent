/*
 * fpvos_air_test.c — the air unit's power: when it is asked for another, how the request goes out, and what is shown.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_air.h"
#include "fpvos_link.h"

#define S 1000000u
static fpvos_air a;
static ar8030_air_report r;
static uint64_t now = 100u * S;
static int say, value;

static void fresh(int low, int setting, int mw, int temp) {
    memset(&a, 0, sizeof a);
    r = (ar8030_air_report){ .temp_c = temp, .power = (uint16_t)mw, .low_power = (int8_t)low, .low_setting = (int8_t)setting, .count = 9u };
}

static int step(fpvos_air_want w, int linked) { /* a second later */
    now += S;
    if (linked) r.count += 4u;
    return fpvos_air_step(&a, &w, &r, linked, now, &say, &value);
}

static void test_ask(void) {
    const fpvos_air_want keep = { 0, 1 }, w200 = { 200, 1 }, off = { 200, 0 };
    int n = 0;
    fresh(1, 1, 25, 50);
    for (int i = 0; i < 20; i++) assert(step(keep, i > 3) == 0);        /* as it is: nothing is sent */
    fresh(1, 1, 25, 50);
    assert(step(w200, 0) == 0);
    fpvos_air_want w = w200;
    now += S;
    assert(fpvos_air_step(&a, &w, &r, 1, now, &say, &value) == 0);      /* a report from before the link */
    for (int i = 0; i < 30; i++) {
        const int ask = step(w200, 1);
        assert(!ask || (ask == FPVOS_AIR_ASK_POWER && i % 3 == 0));
        n += ask != 0;
    }
    assert(n == (int)FPVOS_AIR_TRIES);                                  /* it does not take it: no more */
    assert(step(off, 1) == FPVOS_AIR_ASK_LOW);                          /* another setting, at once */
    r.low_setting = 0;
    r.power = 200;
    for (int i = 0; i < 10; i++) assert(step(off, 1) == 0);             /* taken */
    r.power = 25;                                                       /* another air unit, or it was set there */
    assert(step(off, 0) == 0 && step(off, 1) == FPVOS_AIR_ASK_POWER);
    fresh(1, -1, 25, 50);                                               /* it does not say what is set */
    for (int i = 0; i < 10; i++) assert(!(step(off, 1) & FPVOS_AIR_ASK_LOW));
}

static void quiet(fpvos_air_want w, int n) { while (n--) { step(w, 1); assert(say == FPVOS_AIR_SAY_NONE); } }

/* It gets hot: said once, again only after it has cooled down; and not on top of the message that says so already */
static void test_warm(void) {
    const fpvos_air_want on = { 0, 1 }, off = { 0, 0 };
    char text[64];
    fresh(1, 1, 200, 60);
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_LOW);
    quiet(on, 3);
    r.temp_c = 88;
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_WARM && value == 88 && fpvos_air_text(say, value, text, sizeof text) && !strcmp(text, "Air unit hot (88 C): video may stop"));
    r.temp_c = 95;
    quiet(on, 5);
    r.temp_c = 81;
    quiet(on, 2);
    r.temp_c = 92;
    quiet(on, 2);
    r.temp_c = 79;
    quiet(on, 2);
    r.temp_c = 90;
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_WARM);
    r.temp_c = AR8030_NO_TEMP;
    quiet(on, 2);
    fresh(1, 0, 200, 96); /* low power because of that */
    step(off, 1);
    assert(say == FPVOS_AIR_SAY_HOT);
    quiet(off, 5);
}

static void test_say(void) {
    const fpvos_air_want on = { 0, 1 }, off = { 0, 0 };
    fresh(1, 1, 200, 50);
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_LOW);
    quiet(on, 5);
    r.temp_c = 97;                                                      /* hot: it was at low power before, so only that */
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_WARM && value == 97);
    quiet(on, 5);
    r.low_power = 0;                                                    /* armed */
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_FULL && value == 200);
    quiet(on, 5);
    step(on, 0);                                                        /* a gap in the link: nothing new */
    quiet(on, 5);
    r.low_power = 1;
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_LOW);

    fresh(0, 0, 200, 50);                                               /* off from the start */
    quiet(off, 5);
    r.low_power = 1, r.temp_c = 95;
    step(off, 1);
    assert(say == FPVOS_AIR_SAY_HOT && value == 95);
    r.temp_c = 86;                                                      /* nearly over */
    quiet(off, 3);
    r.low_power = 0;
    step(off, 1);
    assert(say == FPVOS_AIR_SAY_FULL);
    r.low_power = 1, r.temp_c = 60;                                     /* switched on: the setting's report comes later */
    quiet(on, 2);
    r.low_setting = 1;
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_LOW);

    fresh(1, -1, 200, 50);                                              /* why is not known: it waits a little */
    quiet(on, 3);
    step(on, 1);
    assert(say == FPVOS_AIR_SAY_LOW);
    fresh(1, 1, 25, 50);                                                /* full power is no more than low */
    step(on, 1);
    r.low_power = 0;
    quiet(on, 5);
    fresh(-1, -1, 200, 50);
    quiet(on, 10);
}

/* An Ascent Lite sends 19 dBm at most whatever it is set to, and may have been set to more by another receiver */
static void test_lite(void) {
    const fpvos_air_want on = { 201, 1 };
    int32_t said = -1;
    for (int named = 0; named < 2; named++) {
        fresh(1, 1, 201, 50);
        r.fine_power = 1;
        step(on, 0);
        if (named) snprintf(r.model, sizeof r.model, "Ascent Lite"), r.models++;
        step(on, 1);
        assert(say == FPVOS_AIR_SAY_LOW);
        r.low_power = 0;
        step(on, 1);
        assert(say == FPVOS_AIR_SAY_FULL);
        said = value;
        assert(said == (named ? 101 : 201));                            /* "up to 100 mW" */
    }
    /* others as before, also when they have not said yet which levels they have */
    static const struct { const char *model; int power, said; } k[] = { { "BETAFPV P1 Air", 201, 201 }, { "BETAFPV P1 Air", 200, 200 },
        { "BETAFPV P1 Air", 501, 201 }, { "Ascent Lite", 200, 100 }, { "Ascent Lite", 101, 101 }, { "Ascent Lite+", 501, 501 }, { "Ascent GT Pro 4W", 4001, 4001 }, { "Something new", 501, 501 } };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        fresh(0, 1, k[i].power, 50);
        snprintf(r.model, sizeof r.model, "%s", k[i].model);
        r.models++;
        assert(fpvos_air_sends(&a, &r) == k[i].said);
    }
    fresh(0, 1, 201, 50);
    snprintf(r.model, sizeof r.model, "Ascent Lite");
    /* what counts as full power, for the samples kept of it: 19 dBm there, more than 20 elsewhere */
    r.dbm = 18.6f;
    assert(fpvos_air_full(&r));
    r.dbm = 13.0f;
    assert(!fpvos_air_full(&r));
    snprintf(r.model, sizeof r.model, "BETAFPV P1 Air");
    r.dbm = 18.6f;
    assert(!fpvos_air_full(&r));
    r.dbm = 22.5f;
    assert(fpvos_air_full(&r));
    r.low_power = 1;
    assert(!fpvos_air_full(&r));
}

/* From 95 C, disarmed, it switches its camera off and by itself on again below 87: nothing to ask for, but to be said */
static void test_camera_off(void) {
    const fpvos_air_want on = { 101, 1 };
    fresh(1, 1, 101, 50);
    step(on, 1);
    r.encoder = 0, r.paused = 0, r.camera_off = 0;
    assert(fpvos_air_camera_gone(&r));
    r.camera_off = -1;
    assert(fpvos_air_camera_gone(&r));                                  /* one that does not say */
    r.paused = 1;
    assert(!fpvos_air_camera_gone(&r));
    r.paused = 0, r.camera_off = 1, r.temp_c = 95;
    assert(!fpvos_air_camera_gone(&r));
    int times = 0;
    for (int i = 0; i < 6; i++) {
        step(on, 1);
        if (say == FPVOS_AIR_SAY_CAMERA) times++;
    }
    assert(times == 1);
    char text[64];
    assert(fpvos_air_text(FPVOS_AIR_SAY_CAMERA, 95, text, sizeof text) && !strcmp(text, "Air unit hot (95 C): camera off to cool"));
    r.camera_off = 0, r.encoder = 1, r.temp_c = 86;
    quiet(on, 3);
    r.camera_off = 1, r.temp_c = 95;                                    /* once more */
    times = 0;
    for (int i = 0; i < 6; i++) step(on, 1), times += say == FPVOS_AIR_SAY_CAMERA;
    assert(times == 1);
}

/* A level the air unit does not have would be taken for "up to 500 mW" */
static void test_fit(void) {
    fresh(0, 1, 201, 50);
    assert(fpvos_air_fit(201, &a, &r) == 201 && fpvos_air_fit(25, &a, &r) == 25 && fpvos_air_fit(0, &a, &r) == 0);
    assert(!fpvos_air_fit(151, &a, &r) && !fpvos_air_fit(400, &a, &r));   /* it has not said yet */
    r.versions = 1u;
    assert(fpvos_air_fit(150, &a, &r) == 100 && fpvos_air_fit(151, &a, &r) == 101 && fpvos_air_fit(316, &a, &r) == 200 && fpvos_air_fit(317, &a, &r) == 101);
    assert(!fpvos_air_fit(401, &a, &r));                                  /* the other message */
    r.fine_power = 1;
    assert(fpvos_air_fit(150, &a, &r) == 150 && fpvos_air_fit(317, &a, &r) == 317 && !fpvos_air_fit(401, &a, &r));
    r.infos = 1u;
    assert(fpvos_air_fit(400, &a, &r) == 316 && fpvos_air_fit(401, &a, &r) == 317);
    r.has = AR8030_AIR_PWR400;
    assert(fpvos_air_fit(400, &a, &r) == 400 && fpvos_air_fit(401, &a, &r) == 401);
    assert(!fpvos_air_fit(4001, &a, &r));                                 /* which model? */
    r.models++;
    snprintf(r.model, sizeof r.model, "Ascent Lite+");
    assert(fpvos_air_fit(4001, &a, &r) == 501);
    snprintf(r.model, sizeof r.model, "Ascent GT Pro 4W");
    assert(fpvos_air_fit(4001, &a, &r) == 4001 && fpvos_air_fit(1001, &a, &r) == 1001);
    r.power = 4001, r.low_power = 0;
    assert(fpvos_air_most(&a, &(fpvos_air_want){ 4001, 1 }, &r) == 33);   /* kestrel-air's own table */
    step((fpvos_air_want){ 0, 1 }, 0);                                    /* no link: forgotten */
    assert(!fpvos_air_fit(151, &a, &r) && !fpvos_air_fit(401, &a, &r));
}

/* The list: what each air unit has, and which of it is set */
static void test_offer(void) {
    static const struct { const char *model; int fine, pwr400; const char *list; } k[] = {
        { "", 0, 0, "25=25 101=100 201=200 " }, { "BETAFPV P1 Air", 1, 0, "25=25 101=100 151=150 201=200 " },
        { "BETAFPV P1 Air", 0, 0, "25=25 101=100 " }, { "Ascent Lite", 1, 0, "25=25 101=100 " },
        { "Ascent Lite+", 1, 1, "25=25 101=100 151=150 201=200 317=316 401=400 501=500 " }, { "Ascent Lite+", 0, 0, "25=25 101=100 501=500 " },
        { "Ascent GT Pro 4W", 1, 1, "25=25 101=100 151=150 201=200 317=316 401=400 501=500 1001=1000 2001=2000 4001=4000 " },
        { "Ascent GT Pro 4W", 0, 0, "25=25 101=100 501=500 " }, { "Ascent Nexus X5", 1, 0, "25=25 101=100 151=150 201=200 317=316 501=500 " }, { "Something new", 1, 0, "25=25 101=100 151=150 201=200 " } };
    fpvos_air_choice c[FPVOS_AIR_LEVELS];
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        char text[200], back[80];
        int fine, pwr400, n = fpvos_air_offer(k[i].model, k[i].fine, k[i].pwr400, c), at = 0;
        for (int j = 0; j < n; j++) at += snprintf(text + at, sizeof text - (size_t)at, "%d=%d ", c[j].power, c[j].mw);
        assert(!strcmp(text, k[i].list));
        for (int j = 0; j < n; j++) assert(fpvos_air_chosen(c, n, c[j].power) == j);
        ar8030_air_report v = { .fine_power = k[i].fine, .has = k[i].pwr400 ? AR8030_AIR_PWR400 : 0u };
        snprintf(v.model, sizeof v.model, "%s", k[i].model);
        assert(fpvos_air_note(&v, text, sizeof text) == 0);
        fpvos_air_noted(text, &fine, &pwr400, back, sizeof back);
        assert(strtoul(strchr(text, '\n') + 1, NULL, 16) == fpvos_video_need(FPVOS_VIDEO_ALL)); /* it lists no video modes */
        assert(!strcmp(back, k[i].model) && fine == k[i].fine && pwr400 == k[i].pwr400);
    }
    assert(fpvos_air_chosen(c, fpvos_air_offer("Ascent Lite", 1, 0, c), 501) == 1); /* set for another one */
    assert(fpvos_air_chosen(c, fpvos_air_offer("BETAFPV P1 Air", 1, 0, c), 317) == 3);
    ar8030_air_report v = { .videos = 5u, .p864 = 1 };
    char note[64];
    assert(fpvos_air_note(&v, note, sizeof note) == 0);
    assert(strtoul(strchr(note, '\n') + 1, NULL, 16) == (5u | fpvos_video_need(FPVOS_VIDEO_ALL) | fpvos_video_need(FPVOS_VIDEO_864P120)));
    v.videos_listed = 1;
    assert(fpvos_air_note(&v, note, sizeof note) == 0 && strtoul(strchr(note, '\n') + 1, NULL, 16) == 5u);
    char none[8];
    int fine, pwr400;
    fpvos_air_noted("", &fine, &pwr400, none, sizeof none);
    assert(!none[0] && !fine && !pwr400);
}

/* The setting, and how far the modem may go with it */
static void test_most(void) {
    assert(fpvos_air_parse("25 mW", 7) == 25 && fpvos_air_parse("Up to 100 mW", 7) == 101 && fpvos_air_parse("Up to 200 mW", 7) == 201);
    assert(fpvos_air_parse("Up to 500 mW", 7) == 501 && fpvos_air_parse("200 mW", 7) == 201 && fpvos_air_parse("Keep", 7) == 7 && fpvos_air_parse("", 7) == 7);
    static const struct { const char *text; int mw, dbm; } u[] = { { "Up to 150 mW", 151, 21 }, { "Up to 316 mW", 317, 24 }, { "Up to 400 mW\n", 401, 25 },
        { "Up to 101 mW", 7, 0 }, { "Up to 4 W", 7, 0 } };
    for (size_t i = 0; i < sizeof u / sizeof u[0]; i++) {
        const fpvos_air_want w = { fpvos_air_parse(u[i].text, 7), 1 };
        assert(w.power == u[i].mw);
        fresh(0, 1, w.power, 50);
        assert(fpvos_air_most(&a, &w, &r) == u[i].dbm);                 /* 0: the modem leaves a fixed one alone */
    }
    const fpvos_air_want w201 = { 201, 1 }, w25 = { 25, 1 }, keep = { 0, 1 };
    fresh(0, 1, 201, 50);
    assert(fpvos_air_most(&a, &w201, &r) == 22 && !fpvos_air_most(&a, &w25, &r) && !fpvos_air_most(&a, &keep, &r));
    r.power = 200;                                                      /* a fixed one: it has not taken ours */
    assert(!fpvos_air_most(&a, &w201, &r));
    r.power = 25;
    assert(!fpvos_air_most(&a, &w25, &r));
    fresh(1, 1, 201, 50);                                               /* low power, or it does not say */
    assert(!fpvos_air_most(&a, &w201, &r));
    r.low_power = -1;
    assert(!fpvos_air_most(&a, &w201, &r));
    /* By its model, once it has said that in this link */
    static const struct { const char *model; int m101, m201, m501; } k[] = { { "BETAFPV P1 Air", 19, 22, 23 }, { "Ascent Lite", 19, 19, 19 },
        { "Ascent Lite+", 19, 22, 26 }, { "Ascent GT Pro 4W", 17, 20, 24 }, { "HGLRC Draco A2 Pro Air", 19, 22, 26 }, { "Something new", 19, 22, 26 } };
    const fpvos_air_want w101 = { 101, 1 }, w501 = { 501, 1 };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        fresh(0, 1, 501, 50);
        a.models = r.models = 3u;
        snprintf(r.model, sizeof r.model, "%s", k[i].model);
        assert(fpvos_air_most(&a, &w501, &r) == 26);                    /* that was the last link's */
        r.models++;
        assert(fpvos_air_most(&a, &w501, &r) == k[i].m501);
        r.power = 201;
        assert(fpvos_air_most(&a, &w201, &r) == k[i].m201);
        r.power = 101;
        assert(fpvos_air_most(&a, &w101, &r) == k[i].m101);
        step(w101, 0);                                                  /* no link: forgotten */
        assert(a.models == r.models && fpvos_air_most(&a, &w101, &r) == 19);
    }
}

static void test_text(void) {
    char t[64];
    assert(!fpvos_air_text(FPVOS_AIR_SAY_NONE, 0, t, sizeof t) && !t[0] && !fpvos_air_text(9, 0, t, sizeof t));
    assert(fpvos_air_text(FPVOS_AIR_SAY_LOW, 0, t, sizeof t) && !strcmp(t, "Air unit: low power until armed"));
    assert(fpvos_air_text(FPVOS_AIR_SAY_HOT, 96, t, sizeof t) && !strcmp(t, "Air unit hot (96 C): low power"));
    assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, 200, t, sizeof t) && !strcmp(t, "Air unit: full power, 200 mW"));
    assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, 201, t, sizeof t) && !strcmp(t, "Air unit: full power, up to 200 mW"));
    assert(fpvos_air_text(FPVOS_AIR_SAY_FULL, 317, t, sizeof t) && !strcmp(t, "Air unit: full power, up to 316 mW"));
}

/* Is `cmd` in the packet, with this content? */
static int has(const uint8_t *p, size_t len, uint8_t cmd, const uint8_t *pay, size_t n) {
    for (size_t i = 0; i + 7u + n <= len; i++)
        if (p[i] == 0xfeu && p[i + 1] == 0xa5u && p[i + 6] == cmd && !memcmp(p + i + 7, pay, n)) return p[i + 3] + 1; /* its number */
    return 0;
}

static void test_link(void) {
    const uint8_t ground[4] = { 1, 2, 3, 4 }, mw[2] = { 200, 0 }, off = 0;
    uint8_t seq, packet[FPVOS_REPLY_PACKET_MAX], ctl[7];
    fpvos_link l;
    fpvos_link_init(&l, ground, 15u, 0, 7u);
    l.have_air = 1;
    fpvos_link_ask_power(&l, 200u);
    fpvos_link_ask_low(&l, 0);
    fpvos_link_ask_keyframe(&l);
    assert(fpvos_link_commands(&l));
    const fpvos_link always = fpvos_link_always(&l);
    assert(!fpvos_link_commands(&always));
    for (unsigned i = 0; i < 3u * FPVOS_LINK_REPEAT; i++) {             /* the picture first */
        const size_t len = fpvos_link_next(&l, &seq, packet, ctl);
        const uint8_t one = 1u;
        if (i < FPVOS_LINK_REPEAT) assert(has(packet, len, AR8030_CMD_KEYFRAME, &one, 1u) == 10);
        else if (i < 2u * FPVOS_LINK_REPEAT) assert(has(packet, len, AR8030_CMD_POWER, mw, 2u) == 8);
        else assert(has(packet, len, AR8030_CMD_STANDBY, &off, 1u) == 9);
    }
    assert(!fpvos_link_commands(&l));
}

int main(void) {
    test_warm();
    test_ask();
    test_say();
    test_lite();
    test_camera_off();
    test_fit();
    test_offer();
    test_most();
    test_text();
    test_link();
    printf("fpvos_air_test: OK\n");
    return 0;
}
