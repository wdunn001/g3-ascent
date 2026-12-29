/*
 * fpvos_air.h — the air unit's power: what the settings ask of it, and what the goggles say about it.
 *
 * kestrel-air sends at 13 dBm until its flight controller reports armed, if its setting says so (on from the factory), and
 * disarmed and hot (from 95 C until under 87 C) whatever that says. Armed it sends at the power set. It keeps both settings
 * over a restart, so they are only sent when its reports name others.
 *
 * Pure logic with no I/O or clock, for the host test.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_AIR_H
#define FPVOS_AIR_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ar8030_osd.h"
#include "fpvos_video.h"

#define FPVOS_AIR_TRIES    3u         /* then it does not take it */
#define FPVOS_AIR_EVERY_US 3000000u   /* it names the low power setting every 2 s */
#define FPVOS_AIR_HOT_C    87
#define FPVOS_AIR_WARM_C   88        /* it lost its video at 94 C, and ends at 110 */
#define FPVOS_AIR_COOL_C   80
#define FPVOS_AIR_LEAST_MW 25         /* 13 dBm: low power is no less */

typedef struct {
    int power;      /* mW, and 1 for "up to" that many: 25, 100, 101, 201 ...; 0: as it is (bench) */
    int low_power;  /* low power while disarmed: 0, 1 */
} fpvos_air_want;

enum { FPVOS_AIR_ASK_POWER = 1, FPVOS_AIR_ASK_LOW = 2 };                     /* bits */
enum { FPVOS_AIR_SAY_NONE = 0, FPVOS_AIR_SAY_LOW, FPVOS_AIR_SAY_HOT, FPVOS_AIR_SAY_FULL, FPVOS_AIR_SAY_WARM, FPVOS_AIR_SAY_CAMERA }; /* also on the wire to the preload */

typedef struct {
    fpvos_air_want want;
    int      heard;                 /* a report since the link began, */
    uint64_t heard_us;              /* the first one's time */
    uint64_t count;                 /* reports when there was no link, */
    uint32_t models, infos, versions; /* and how often a model had been named, and what it has: the next link may be another one's */
    unsigned power_tries, low_tries;
    uint64_t power_us, low_us;
    int      told;                  /* the last FPVOS_AIR_SAY_*, also one that was not worth saying */
    int      warm;                  /* that it gets hot has been said, */
    int      camera;                /* and that its camera is off for it */
} fpvos_air;

/* Its levels in mW and dBm (kestrel-air's power_levels.h): what it has always had, what it has if it says so (fine_power), and the one for
 * the strongest (AR8030_AIR_PWR400), and what only the GT Pro has. Its dBm are 2 lower throughout: fpvos_air_most() */
enum { FPVOS_AIR_ALL, FPVOS_AIR_FINE, FPVOS_AIR_PWR400, FPVOS_AIR_GT };
static const struct { int mw, dbm, who; } k_fpvos_air[] = {
    { 25, 13, FPVOS_AIR_ALL }, { 100, 19, FPVOS_AIR_ALL }, { 150, 21, FPVOS_AIR_FINE }, { 200, 22, FPVOS_AIR_ALL },
    { 316, 24, FPVOS_AIR_FINE }, { 400, 25, FPVOS_AIR_PWR400 }, { 500, 26, FPVOS_AIR_ALL },
    { 1000, 29, FPVOS_AIR_GT }, { 2000, 32, FPVOS_AIR_GT }, { 4000, 35, FPVOS_AIR_GT },
};
#define FPVOS_AIR_LEVELS ((int)(sizeof k_fpvos_air / sizeof k_fpvos_air[0]))

/* The row of a power: its own, or the one it goes up to; -1: there is none */
static inline int fpvos_air_level(int power) {
    for (int i = 0; i < FPVOS_AIR_LEVELS; i++)
        if (power == k_fpvos_air[i].mw || (i && power == k_fpvos_air[i].mw + 1)) return i;
    return -1;
}

/* The setting "Air unit power" of older versions of the menu: "25 mW", "Up to 200 mW", "200 mW" for up to that too; anything else counts as
 * `other`. */
static inline int fpvos_air_parse(const char *s, int other) {
    while (*s && (*s < '0' || *s > '9')) s++;
    int mw = 0;
    while (*s >= '0' && *s <= '9' && mw < 100000) mw = mw * 10 + (*s++ - '0'); /* (atoi() is undefined for a number too long for an int) */
    const int i = fpvos_air_level(mw);
    if (i < 0 || mw != k_fpvos_air[i].mw) return other;
    return k_fpvos_air[i].mw + (i > 0);
}

/* What to ask this air unit for: it takes a level it does not have for "up to 500 mW", so the next lower one it has.
 * 0: it has not said yet in this link whether it has it */
static inline int fpvos_air_fit(int power, const fpvos_air *a, const ar8030_air_report *r) {
    int i = fpvos_air_level(power);
    if (i < 0 || k_fpvos_air[i].who == FPVOS_AIR_ALL) return power;
    if (r->versions == a->versions || (k_fpvos_air[i].who == FPVOS_AIR_PWR400 && r->infos == a->infos)) return 0;
    if (k_fpvos_air[i].who == FPVOS_AIR_GT && r->models == a->models) return 0;
    const int up_to = power != k_fpvos_air[i].mw;
    while ((k_fpvos_air[i].who == FPVOS_AIR_GT && !strstr(r->model, "GT Pro")) || (k_fpvos_air[i].who == FPVOS_AIR_PWR400 && !(r->has & AR8030_AIR_PWR400)) || (k_fpvos_air[i].who != FPVOS_AIR_ALL && r->fine_power != 1) ||
           (up_to && r->fine_power != 1 && k_fpvos_air[i].mw == 200)) i--; /* ("up to 200" came with the finer ones) */
    return k_fpvos_air[i].mw + up_to;
}

/* What the air unit with this name can send at most, dBm (kestrel-air's model_max_dbm(), 2026-12-26); 0: not a name we know. `gt`: its levels are
 * lower by name, two antennas share the power */
static inline int fpvos_air_can(const char *model, int *gt) {
    *gt = strstr(model, "GT Pro") != NULL;
    return *gt ? 34 : strstr(model, "P1 Air") ? 23 : strstr(model, "Draco") ? 28 : strstr(model, "Ascent Lite+") ? 26 : strstr(model, "Ascent Lite") ? 19 : 0;
}

/* What the list "Air unit power" has for the air unit with this name, lowest first: the power to set, and the mW to show. As fpvOS's receiver has
 * it (kestrel-gnd's power.hpp): a P1 Air up to 200 mW, since it would not give more, an Ascent Lite up to 100, a GT Pro up to 4 W, the others
 * up to 500. One not known ("": none linked yet) gets the common ones. `fine`, `pwr400`: it has said it has those.
 * Returns how many */
typedef struct { int power, mw; } fpvos_air_choice;
static inline int fpvos_air_offer(const char *model, int fine, int pwr400, fpvos_air_choice out[FPVOS_AIR_LEVELS]) {
    int gt, n = 0;
    const int can = fpvos_air_can(model, &gt), known = can || strstr(model, "Nexus X5");
    const int most = can == 19 ? 100 : can == 23 || !known ? 200 : gt ? 4000 : 500;
    for (int i = 0; i < FPVOS_AIR_LEVELS && k_fpvos_air[i].mw <= most; i++) {
        const int who = k_fpvos_air[i].who, mw = k_fpvos_air[i].mw;
        if ((who == FPVOS_AIR_FINE || (mw == 200 && known)) && !fine) continue; /* ("up to 200" came with the finer ones) */
        if ((who == FPVOS_AIR_PWR400 && !pwr400) || (who == FPVOS_AIR_GT && !fine)) continue;
        out[n++] = (fpvos_air_choice){ mw + (i > 0), mw };
    }
    return n;
}

/* The one of them that this power comes to: itself, else the next lower one */
static inline int fpvos_air_chosen(const fpvos_air_choice *k, int n, int power) {
    while (n > 1 && k[n - 1].power > power) n--;
    return n - 1;
}

/* What the session found the air unit to be (run/fpvos/vtx), for that list; on a second line its video modes, by the rows of fpvos_video.h */
static inline int fpvos_air_note(const ar8030_air_report *r, char *out, size_t cap) {
    const uint32_t more = r->videos_listed ? 0u : fpvos_video_need(FPVOS_VIDEO_ALL) | (r->p864 ? fpvos_video_need(FPVOS_VIDEO_864P120) : 0u);
    const int n = snprintf(out, cap, "%d %d %s\n%x\n", r->fine_power == 1, (r->has & AR8030_AIR_PWR400) != 0, r->model, (unsigned)(r->videos | more));
    return n > 0 && (size_t)n < cap ? 0 : -1;
}
static inline void fpvos_air_noted(const char *s, int *fine, int *pwr400, char *model, size_t cap) {
    int at = 0;
    *fine = *pwr400 = 0;
    model[0] = 0;
    if (sscanf(s, "%d %d%n", fine, pwr400, &at) != 2 || !at) return;
    s += at + (s[at] == ' ');
    snprintf(model, cap, "%.*s", (int)strcspn(s, "\r\n"), s);
}

/* The highest level the modem may ask it for (fpvos_air_pwr.h), dBm; 0: it takes no requests now. By kestrel-air's power_levels.h and the model, if it
 * has said that since this link began; else the modem finds out itself if it has less. In low power it has that one level and no other. */
static inline int fpvos_air_most(const fpvos_air *a, const fpvos_air_want *want, const ar8030_air_report *r) {
    if (r->low_power != 0 || !want->power || r->power != want->power) return 0;
    int gt;
    const int can = fpvos_air_can(r->models != a->models ? r->model : "", &gt), row = fpvos_air_level(r->power);
    const int level = row > 0 && r->power != k_fpvos_air[row].mw ? k_fpvos_air[row].dbm : 0; /* a fixed one is not to be changed */
    if (!level) return 0;
    return gt ? level - 2 : can && can < level ? can : level;
}

/* Whether it sends at full power now, by its own measurement: more than 20 dBm, or near the most of one that has less (Ascent Lite: 19) */
static inline int fpvos_air_full(const ar8030_air_report *r) {
    int gt;
    const int can = fpvos_air_can(r->model, &gt);
    return r->low_power == 0 && r->dbm > (can && can <= 20 ? (float)can - 3.0f : 20.0f);
}

/* The setting it reports, or what that comes to with this model: an Ascent Lite set to "up to 200 mW" by another receiver says so and sends 100 */
static inline int fpvos_air_sends(const fpvos_air *a, const ar8030_air_report *r) {
    int gt, i = fpvos_air_level(r->power);
    const int can = fpvos_air_can(r->model, &gt);
    if (r->models == a->models || !can || gt || i < 0 || k_fpvos_air[i].dbm <= can) return r->power;
    const int up_to = r->power != k_fpvos_air[i].mw;
    while (i > 0 && k_fpvos_air[i].dbm > can) i--;
    return k_fpvos_air[i].mw + up_to;
}

/* Whether its encoder has stopped for good, so that only another start of the camera brings the video back */
static inline int fpvos_air_camera_gone(const ar8030_air_report *r) { return r->encoder == 0 && !r->paused && r->camera_off != 1; }

static inline int fpvos_air_due(unsigned *tries, uint64_t *last, uint64_t now) {
    if (*tries >= FPVOS_AIR_TRIES || (*tries && now - *last < FPVOS_AIR_EVERY_US)) return 0;
    ++*tries;
    *last = now;
    return 1;
}

static inline int fpvos_air_power(fpvos_air *a, const fpvos_air_want *want, const ar8030_air_report *r, int linked, uint64_t now,
                                 int *say, int *value) {
    *say = FPVOS_AIR_SAY_NONE;
    *value = 0;
    if (a->want.power != want->power) a->power_tries = 0u;
    if (a->want.low_power != want->low_power) a->low_tries = 0u;
    a->want = *want;
    if (!linked) {
        a->heard = 0;
        a->count = r->count;
        a->models = r->models;
        a->infos = r->infos;
        a->versions = r->versions;
        a->power_tries = a->low_tries = 0u;
        return 0;
    }
    if (r->count == a->count && !a->heard) return 0; /* an old one */
    if (!a->heard) a->heard = 1, a->heard_us = now;

    int ask = 0;
    if (want->power && r->power != want->power && fpvos_air_due(&a->power_tries, &a->power_us, now)) ask |= FPVOS_AIR_ASK_POWER;
    if (r->low_setting >= 0 && r->low_setting != want->low_power && fpvos_air_due(&a->low_tries, &a->low_us, now)) ask |= FPVOS_AIR_ASK_LOW;

    int is = FPVOS_AIR_SAY_FULL;
    if (r->low_power < 0) return ask;
    if (r->low_power) {
        if (r->low_setting < 0 && now - a->heard_us < FPVOS_AIR_EVERY_US) return ask; /* why is not known yet */
        is = FPVOS_AIR_SAY_LOW;
        if (r->low_setting == 0) {
            if (a->told == FPVOS_AIR_SAY_HOT || r->temp_c < FPVOS_AIR_HOT_C) return ask; /* said, or one of the two is older */
            is = FPVOS_AIR_SAY_HOT;
        }
    }
    if (is == a->told) return ask;
    const int first = a->told == FPVOS_AIR_SAY_NONE;
    a->told = is;
    if (is == FPVOS_AIR_SAY_FULL && (first || r->power <= FPVOS_AIR_LEAST_MW)) return ask; /* nothing has changed */
    *say = is;
    *value = is == FPVOS_AIR_SAY_FULL ? fpvos_air_sends(a, r) : is == FPVOS_AIR_SAY_HOT ? r->temp_c : 0;
    return ask;
}

/* About once a second. Returns what to ask for (FPVOS_AIR_ASK_*); *say: what to show, *value: its mW, or C */
static inline int fpvos_air_step(fpvos_air *a, const fpvos_air_want *want, const ar8030_air_report *r, int linked, uint64_t now,
                                 int *say, int *value) {
    const int ask = fpvos_air_power(a, want, r, linked, now, say, value);
    if (!a->heard || r->temp_c == AR8030_NO_TEMP) return ask;
    if (r->camera_off != 1) a->camera = 0;
    else if (!a->camera && *say == FPVOS_AIR_SAY_NONE) { /* from 95 C, disarmed; below 87 it switches it on again */
        a->camera = a->warm = 1;
        *say = FPVOS_AIR_SAY_CAMERA;
        *value = r->temp_c;
        return ask;
    }
    if (r->temp_c < FPVOS_AIR_COOL_C || *say == FPVOS_AIR_SAY_HOT) a->warm = *say == FPVOS_AIR_SAY_HOT;
    if (r->temp_c < FPVOS_AIR_WARM_C || a->warm || *say != FPVOS_AIR_SAY_NONE) return ask;
    a->warm = 1;
    *say = FPVOS_AIR_SAY_WARM;
    *value = r->temp_c;
    return ask;
}

/* The message in the goggles. Returns 0 for one there is not. Plain ASCII: DJI's UI takes one byte as one character. */
static inline int fpvos_air_text(int say, int value, char *out, size_t cap) {
    if (cap) out[0] = 0;
    switch (say) {
    case FPVOS_AIR_SAY_LOW: return snprintf(out, cap, "Air unit: low power until armed") > 0;
    case FPVOS_AIR_SAY_HOT: return snprintf(out, cap, "Air unit hot (%d C): low power", value) > 0;
    case FPVOS_AIR_SAY_CAMERA: return snprintf(out, cap, "Air unit hot (%d C): camera off to cool", value) > 0;
    case FPVOS_AIR_SAY_WARM: return snprintf(out, cap, "Air unit hot (%d C): video may stop", value) > 0;
    case FPVOS_AIR_SAY_FULL: {
        /* 101, 201 ...: up to 100, 200 mW, as the link needs (kestrel-air's power_levels.h) */
        const int row = fpvos_air_level(value), most = row > 0 && value != k_fpvos_air[row].mw;
        return snprintf(out, cap, "Air unit: full power, %s%d mW", most ? "up to " : "", value - most) > 0;
    }
    default: return 0;
    }
}

#endif /* FPVOS_AIR_H */
