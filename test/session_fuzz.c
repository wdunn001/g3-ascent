/*
 * session_fuzz.c — deterministic fuzz of the session command line and state files fpvos_session.c reads (ASan/UBSan).
 *
 * Each round builds settings and data-directory files with structured fields and noise, then calls the session helpers.
 * Counters in fpvos_session.c must all be non-zero afterward.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fpvos_channels.h"
#include "fpvos_session.h"
#include "fpvos_unit.h"
#include "fpvos_view_internal.h"
#include "tg_fpvos_contract.h"

#define ROUNDS 2500u

volatile sig_atomic_t g_stop;

static uint32_t g_rng;
static char g_data[] = "/tmp/session_fuzz_data_XXXXXX";
static char g_settings[] = "/tmp/session_fuzz_set_XXXXXX";
static char g_tgd[] = "/tmp/session_fuzz_tgd_XXXXXX";
static char g_run[] = "/tmp/session_fuzz_run_XXXXXX";

const char *fpvos_run_root(void) { return g_run; }

static const char *k_width_v[] = { "", "5 MHz\n", "20 MHz\n", "40 MHz\n", "999 MHz\n", "7\n" };
static const char *k_air_v[] = { "", "25 mW\n", "Up to 500 mW\n", "Keep\n", "200 mW\n", "Up to 4 W\n" };
static const char *k_video_v[] = { "", "1280x720@60\n", "1920x1080@60\n", "bad\n", "1280x720@999\n" };
static const char *k_power_v[] = { "", "25\n", "101\n", "501\n", "-1\n", "99999\n" };
static const char *k_mcs_v[] = { "MCS 8\n", "MCS 0\n", "MCS 99\n" };
static const char *k_profile_v[] = { "Low latency\n", "Quality\n", "Balanced\n" };
static const char *k_strips_v[] = { "Off\n", "3\n", "4\n", "9\n" };
static const char *k_wb_v[] = { "Auto\n", "Temperature\n", "Lock current\n" };
static const char *k_kelvin_v[] = { "5500\n", "2000\n", "12000\n", "4300\n" };
static const char *k_channels[] = { "15\n", "23\n", "24\n", "25\n", "99\n", "-3\n", "garbage\n" };

static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return n ? g_rng % n : 0;
}

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    assert(f);
    assert(fputs(text, f) >= 0 && fclose(f) == 0);
}

static void write_settings(unsigned seed_mix) {
    char buf[4096];
    size_t n = 0;
    buf[0] = 0;
    static const char *k_low_v[] = { "0\n", "1\n", "x\n" };
    static const char *k_sync_v[] = { "0\n", "1\n" };
    static const char *k_rot_v[] = { "Off\n", "180 degrees\n", "upside\n" };
    static const char *k_ev_v[] = { "0\n", "+0.7\n", "big\n" };
    static const char *k_kbps_v[] = { "8 Mbps\n", "25 Mbps\n" };
    const struct { const char *k; const char *const *v; size_t nv; } tbl[] = {
        { TG_FPVOS_WIDTH_KEY, k_width_v, sizeof k_width_v / sizeof *k_width_v },
        { TG_FPVOS_AIR_POWER_KEY, k_air_v, sizeof k_air_v / sizeof *k_air_v },
        { TG_FPVOS_LOW_POWER_KEY, k_low_v, sizeof k_low_v / sizeof *k_low_v },
        { TG_FPVOS_MAX_MCS_KEY, k_mcs_v, sizeof k_mcs_v / sizeof *k_mcs_v },
        { TG_FPVOS_PROFILE_KEY, k_profile_v, sizeof k_profile_v / sizeof *k_profile_v },
        { TG_FPVOS_STRIPS_KEY, k_strips_v, sizeof k_strips_v / sizeof *k_strips_v },
        { TG_FPVOS_SYNC_KEY, k_sync_v, sizeof k_sync_v / sizeof *k_sync_v },
        { TG_FPVOS_WB_KEY, k_wb_v, sizeof k_wb_v / sizeof *k_wb_v },
        { TG_FPVOS_WB_KELVIN_KEY, k_kelvin_v, sizeof k_kelvin_v / sizeof *k_kelvin_v },
        { TG_FPVOS_ROTATE_KEY, k_rot_v, sizeof k_rot_v / sizeof *k_rot_v },
        { TG_FPVOS_EV_KEY, k_ev_v, sizeof k_ev_v / sizeof *k_ev_v },
        { TG_FPVOS_KBPS_KEY, k_kbps_v, sizeof k_kbps_v / sizeof *k_kbps_v },
    };
    for (size_t i = 0; i < sizeof tbl / sizeof *tbl; i++)
        if (!rnd(3u + seed_mix % 4))
            n += (size_t)snprintf(buf + n, sizeof buf - n, "%s=%s", tbl[i].k, tbl[i].v[rnd((uint32_t)tbl[i].nv)]);
    if (rnd(4) == 0)
        n += (size_t)snprintf(buf + n, sizeof buf - n, "%s=%s", TG_FPVOS_WIDTH_KEY,
                              "@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@\n");
    assert(n < sizeof buf);
    put(g_settings, buf);
}

static void write_data_files(void) {
    char path[320];
    snprintf(path, sizeof path, "%s/" TG_FPVOS_POWER_FILE, g_data);
    if (rnd(4) == 0)
        unlink(path);
    else
        put(path, k_power_v[rnd((uint32_t)(sizeof k_power_v / sizeof *k_power_v))]);
    snprintf(path, sizeof path, "%s/" TG_FPVOS_VIDEO_FILE, g_data);
    put(path, k_video_v[rnd((uint32_t)(sizeof k_video_v / sizeof *k_video_v))]);
    snprintf(path, sizeof path, "%s/" TG_FPVOS_CONF_FILE, g_data);
    char conf[128];
    snprintf(conf, sizeof conf, "channel=%s", k_channels[rnd((uint32_t)(sizeof k_channels / sizeof *k_channels))]);
    put(path, conf);
    static const char *marks[] = { "e52ed790\n", "01020304 aabbccdd\n", "ff\n", "e52ed790 01020304\n", "\n" };
    snprintf(path, sizeof path, "%s/" TG_FPVOS_UNIT_FILE, g_data);
    put(path, marks[rnd(5)]);
}

static void write_unit_blob(const uint8_t air[4]) {
    char id[9], path[320], text[2048];
    fpvos_unit_name(air, id);
    snprintf(path, sizeof path, "%s/%s-%s", g_data, TG_FPVOS_UNIT_FILE, id);
    size_t n = 0;
    text[0] = 0;
    for (size_t i = 0; i < FPVOS_UNIT_KEYS && n + 80 < sizeof text; i++)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%s\n", k_fpvos_unit[i].key, k_fpvos_unit[i].usual);
    if (rnd(2)) {
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%s\n", TG_FPVOS_POWER_FILE, "201");
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%s\n", TG_FPVOS_VIDEO_FILE, "1280x720@90");
    }
    if (rnd(4) == 0)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%s\n", TG_FPVOS_ROTATE_KEY,
                              "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
    put(path, text);
}

static void touch_settings(void) {
    ar8030_picture_mode m;
    int32_t want[FPVOS_SETS];
    (void)fpvos_setting_width();
    (void)fpvos_setting_power();
    (void)fpvos_setting_air();
    (void)fpvos_setting_video(&m);
    (void)fpvos_setting_max_mcs();
    (void)fpvos_setting_profile();
    (void)fpvos_setting_strips();
    (void)fpvos_setting_sync();
    fpvos_setting_air_set(want);
    fpvos_strips_try((int)(rnd(5)));
    (void)fpvos_strips_tried(2);
    (void)fpvos_strips_tried(3);
    (void)fpvos_ch_load(g_data);
    char move[320];
    snprintf(move, sizeof move, "%s/move_test", g_data);
    put(move, k_channels[rnd((uint32_t)(sizeof k_channels / sizeof *k_channels))]);
    (void)fpvos_ch_file(move);
}

static void touch_units(void) {
    uint8_t air[4];
    for (unsigned i = 0; i < 3u + rnd(4); i++) {
        for (size_t j = 0; j < 4; j++) air[j] = (uint8_t)rnd(256);
        if (rnd(3) == 0) write_unit_blob(air);
        pid_t w = 0;
        const int u = fpvos_unit_use(air, &w);
        if (u == 1 && w > 0) {
            int st;
            assert(waitpid(w, &st, 0) == w);
            if (WIFEXITED(st) && WEXITSTATUS(st) == 0) (void)fpvos_unit_done(air);
        } else if (u == 0 || u == 1)
            (void)fpvos_unit_done(air);
    }
}

static void touch_argv(void) {
    char a0[] = "fpvos_view", a1[] = "session", a2[] = "--pair", a3[] = "--oops", extra[64];
    char *av_pair[] = { a0, a1, a2, NULL };
    char *av_plain[] = { a0, a1, NULL };
    char *av_extra[] = { a0, a1, a3, NULL };
    (void)fpvos_session_fuzz_argv(3, av_pair);
    (void)fpvos_session_fuzz_argv(2, av_plain);
    (void)fpvos_session_fuzz_argv(3, av_extra);
    snprintf(extra, sizeof extra, "--width=auto:%d", fpvos_setting_width());
    ar8030_picture_mode mode = { 1280, 720, 60 };
    fpvos_session_fuzz_plan_receiver(0, NULL);
    fpvos_session_fuzz_plan_receiver(1, &mode);
}

/* One pass per seed so every FUZZ_HIT counter is non-zero before the final assert. */
static void seed_required_paths(void) {
    char path[320];
    ar8030_picture_mode mode;
    assert(mkdir(g_data, 0777) == 0 || errno == EEXIST);
    int32_t want[FPVOS_SETS];
    static const uint8_t air_a[] = { 1, 2, 3, 4 }, air_b[] = { 5, 6, 7, 8 };
    pid_t w = 0;

    put(g_settings, "max_bandwidth=20 MHz\nair_power=25 mW\nwhite_balance=Temperature\nwb_kelvin=99999\n");
    snprintf(path, sizeof path, "%s/" TG_FPVOS_POWER_FILE, g_data);
    put(path, "501\n");
    (void)fpvos_setting_power();
    unlink(path);
    put(g_settings, "air_power=Up to 100 mW\n");
    (void)fpvos_setting_power();
    snprintf(path, sizeof path, "%s/" TG_FPVOS_VIDEO_FILE, g_data);
    put(path, "1280x720@60\n");
    (void)fpvos_setting_video(&mode);
    put(path, "nope\n");
    (void)fpvos_setting_video(&mode);
    put(g_settings, "white_balance=Auto\nwb_kelvin=4300\n");
    fpvos_setting_air_set(want);
    fpvos_strips_try(2);
    (void)fpvos_strips_tried(2);
    fpvos_strips_try(0);
    (void)fpvos_strips_tried(4);
    snprintf(path, sizeof path, "%s/" TG_FPVOS_UNIT_FILE, g_data);
    put(path, "01020304 aabbccdd\n");
    (void)fpvos_unit_use(air_a, &w);
    put(path, "01020304\n");
    (void)fpvos_unit_use(air_a, &w);
    (void)fpvos_unit_use(air_a, &w);
    (void)fpvos_unit_use(air_b, &w);
    if (w > 0) {
        int st;
        (void)waitpid(w, &st, 0);
        (void)fpvos_unit_done(air_b);
    }
    touch_argv();
}

static void one_round(unsigned mix) {
    assert(mkdir(g_data, 0777) == 0 || errno == EEXIST);
    write_settings(mix);
    write_data_files();
    touch_settings();
    touch_units();
    touch_argv();
}

/* Regression: mark with two addresses must not be read past the line (issue found by seed 0xc0ffee00). */
static void regression_mark_line(void) {
    char dir[] = "/tmp/session_fuzz_reg_XXXXXX";
    assert(mkdtemp(dir));
    char mark[320];
    snprintf(mark, sizeof mark, "%s/" TG_FPVOS_UNIT_FILE, dir);
    put(mark, "01020304 aabbccdd\n");
    assert(setenv("TG_DATA_DIR", dir, 1) == 0);
    static const uint8_t air[] = { 0xaa, 0xbb, 0xcc, 0xdd };
    pid_t w = 0;
    (void)fpvos_unit_use(air, &w);
    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    assert(system(cmd) == 0);
    unsetenv("TG_DATA_DIR");
}

static void assert_hits(void) {
    const fpvos_session_fuzz_hit *h = &g_fpvos_session_fuzz_hit;
    printf("session_fuzz: settings key %u miss %u power file %u setting %u video ok %u def %u\n"
           "  wb ok %u bad %u other %u strips on %u off %u match %u clear %u data wr %u unlink %u\n"
           "  unit same %u take %u swap %u load %u file %u nofile %u cmd pair %u plain %u child bind %u mode %u\n",
           h->setting_key, h->setting_miss, h->power_file, h->power_setting, h->video_ok, h->video_def, h->wb_kelvin_ok,
           h->wb_kelvin_bad, h->wb_not_kelvin, h->strips_on, h->strips_off, h->strips_matched, h->strips_clear,
           h->data_write, h->data_unlink, h->unit_same, h->unit_take, h->unit_swap, h->unit_load, h->unit_has_file,
           h->unit_no_file, h->cmd_pair, h->cmd_plain, h->child_bind, h->child_mode);
    assert(h->setting_key && h->setting_miss);
    assert(h->power_file && h->power_setting);
    assert(h->video_ok && h->video_def);
    assert(h->wb_kelvin_ok && h->wb_kelvin_bad && h->wb_not_kelvin);
    assert(h->strips_on && h->strips_off && h->strips_matched && h->strips_clear);
    assert(h->data_write && h->data_unlink);
    assert(h->unit_same && h->unit_take && h->unit_swap && h->unit_load);
    assert(h->unit_has_file && h->unit_no_file);
    assert(h->cmd_pair && h->cmd_plain && h->child_bind && h->child_mode);
}

int main(void) {
    static const uint32_t k_seeds[] = { 1u, 0xc0ffee00u, 0xdeadbeefu };
    assert(mkdtemp(g_data) && mkdtemp(g_run));
    assert(mkstemp(g_settings) >= 0);
    close(open(g_settings, O_RDONLY));
    assert(mkstemp(g_tgd) >= 0);
    put(g_tgd,
        "#!/bin/sh\n[ \"$1 $2 $3\" = 'config set fpvos' ] || exit 0\nexit 0\n");
    assert(chmod(g_tgd, 0755) == 0);
    assert(setenv("TG_DATA_DIR", g_data, 1) == 0);
    assert(setenv("FPVOS_SETTINGS", g_settings, 1) == 0);
    assert(setenv("FPVOS_TGD", g_tgd, 1) == 0);

    regression_mark_line();
    assert(setenv("TG_DATA_DIR", g_data, 1) == 0);
    fpvos_session_fuzz_reset();
    seed_required_paths();

    for (size_t s = 0; s < sizeof k_seeds / sizeof *k_seeds; s++) {
        g_rng = k_seeds[s];
        seed_required_paths();
        for (unsigned r = 0; r < ROUNDS; r++) one_round(r + (unsigned)s);
    }
    assert_hits();
    puts("session_fuzz: ok");

    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf '%s' '%s' '%s'", g_data, g_settings, g_tgd);
    assert(system(cmd) == 0);
    return 0;
}