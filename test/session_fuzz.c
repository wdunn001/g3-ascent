/*
 * session_fuzz.c — deterministic structured fuzz of cmd_session() and state files fpvos_session.c reads (ASan/UBSan).
 *
 * The test drives real session code paths (including child argv construction and tgd exec path), while mutating settings,
 * data files and the command line with long/truncated/binary inputs. Only what the random rounds reach is counted.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <sanitizer/common_interface_defs.h>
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

#define ROUNDS 1200u
#define RUN_ROOTS_MAX 128u
#define CMD_EVERY 50u

volatile sig_atomic_t g_stop;

static uint32_t g_rng;
static char g_data[] = "/tmp/session_fuzz_data_XXXXXX";
static char g_settings[] = "/tmp/session_fuzz_set_XXXXXX";
static char g_tgd[] = "/tmp/session_fuzz_tgd_XXXXXX";
static char g_run[128];
static char g_run_roots[RUN_ROOTS_MAX][128];
static size_t g_run_roots_n;

const char *fpvos_run_root(void) { return g_run; }

static const char *k_width_v[] = { "5 MHz", "20 MHz", "40 MHz", "999 MHz", "7", "" };
static const char *k_air_v[] = { "25 mW", "Up to 500 mW", "Keep", "200 mW", "Up to 4 W", "" };
static const char *k_video_v[] = { "1280x720@60", "1920x1080@60", "bad", "1280x720@999", "" };
static const char *k_power_v[] = { "25\n", "101\n", "501\n", "-1\n", "99999\n", "" };
static const char *k_mcs_v[] = { "MCS 8", "MCS 0", "MCS 99" };
static const char *k_profile_v[] = { "Low latency", "Quality", "Balanced" };
static const char *k_strips_v[] = { "Off", "3", "4", "9" };
static const char *k_wb_v[] = { "Auto", "Temperature", "Lock current" };
static const char *k_kelvin_v[] = { "5500", "2000", "12000", "4300", "99999" };
static const char *k_channels[] = { "15\n", "23\n", "24\n", "25\n", "99\n", "-3\n", "garbage\n" };

static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return n ? g_rng % n : 0;
}

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fputs(text, f) >= 0);
    assert(fclose(f) == 0);
}

static void put_bytes(const char *path, const uint8_t *bytes, size_t n) {
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(fwrite(bytes, 1, n, f) == n);
    assert(fclose(f) == 0);
}

static void rm_rf(const char *path) {
    char cmd[384];
    const int n = snprintf(cmd, sizeof cmd, "rm -rf '%s'", path);
    assert(n > 0 && (size_t)n < sizeof cmd);
    assert(system(cmd) == 0);
}

static void make_run_root(void) {
    char root[] = "/tmp/session_fuzz_run_XXXXXX";
    assert(mkdtemp(root));
    assert(g_run_roots_n < RUN_ROOTS_MAX);
    assert(snprintf(g_run, sizeof g_run, "%s", root) > 0);
    assert(snprintf(g_run_roots[g_run_roots_n], sizeof g_run_roots[0], "%s", root) > 0);
    g_run_roots_n++;
}

static void write_noise(FILE *f, size_t min_len, size_t max_len, int allow_nul, int with_newline) {
    const size_t span = max_len > min_len ? (max_len - min_len + 1u) : 1u;
    const size_t n = min_len + rnd((uint32_t)span);
    for (size_t i = 0; i < n; i++) {
        int b = (int)rnd(256);
        if (!allow_nul && b == 0) b = 'x';
        assert(fputc(b, f) != EOF);
    }
    if (with_newline) assert(fputc('\n', f) != EOF);
}

static void write_setting_line(FILE *f, const char *key, const char *val) {
    assert(fprintf(f, "%s=%s\n", key, val) > 0);
}

static void write_settings(unsigned mix) {
    static const char *k_low_v[] = { "0", "1", "x" };
    static const char *k_sync_v[] = { "0", "1" };
    static const char *k_rot_v[] = { "Off", "180 degrees", "upside" };
    static const char *k_ev_v[] = { "0", "+0.7", "big" };
    static const char *k_kbps_v[] = { "8 Mbps", "25 Mbps" };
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
    FILE *f = fopen(g_settings, "wb");
    assert(f);
    for (size_t i = 0; i < sizeof tbl / sizeof *tbl; i++) {
        switch (rnd(7u + (uint32_t)(mix & 3u))) {
        case 0:
            break;
        case 1:
            write_setting_line(f, tbl[i].k, tbl[i].v[rnd((uint32_t)tbl[i].nv)]);
            break;
        case 2:
            assert(fprintf(f, "%s=", tbl[i].k) > 0);
            write_noise(f, 160u, 360u, 0, 1);
            break;
        case 3:
            assert(fprintf(f, "%s\n", tbl[i].k) > 0);
            break;
        case 4:
            assert(fprintf(f, "%s=", tbl[i].k) > 0);
            write_noise(f, 20u, 60u, 1, 1);
            break;
        case 5:
            write_setting_line(f, "unknown_setting", "###");
            break;
        default:
            write_setting_line(f, tbl[i].k, tbl[i].v[rnd((uint32_t)tbl[i].nv)]);
            write_setting_line(f, tbl[i].k, tbl[i].v[rnd((uint32_t)tbl[i].nv)]);
            break;
        }
    }
    for (unsigned i = 0; i < 1u + rnd(4); i++) write_noise(f, 8u, 90u, 1, rnd(2) == 0);
    assert(fclose(f) == 0);
}

static void write_data_path(const char *name, int kind) {
    char path[320];
    assert(snprintf(path, sizeof path, "%s/%s", g_data, name) > 0);
    if (kind == 0) {
        (void)unlink(path);
        return;
    }
    if (kind == 1) {
        put(path, k_power_v[rnd((uint32_t)(sizeof k_power_v / sizeof *k_power_v))]);
        return;
    }
    if (kind == 2) {
        put(path, k_video_v[rnd((uint32_t)(sizeof k_video_v / sizeof *k_video_v))]);
        return;
    }
    if (kind == 3) {
        char conf[256];
        assert(snprintf(conf, sizeof conf, "channel=%s", k_channels[rnd((uint32_t)(sizeof k_channels / sizeof *k_channels))]) > 0);
        put(path, conf);
        return;
    }
    if (kind == 4) {
        static const char *marks[] = { "e52ed790\n", "01020304 aabbccdd\n", "ff\n", "e52ed790 01020304\n", "\n" };
        put(path, marks[rnd((uint32_t)(sizeof marks / sizeof *marks))]);
        return;
    }
    uint8_t blob[512];
    size_t n = 40u + rnd(240);
    for (size_t i = 0; i < n; i++) blob[i] = (uint8_t)rnd(256);
    if (n > 4u) blob[n / 2u] = 0;
    put_bytes(path, blob, n);
}

static void write_data_files(void) {
    write_data_path(TG_FPVOS_POWER_FILE, (int)rnd(6));
    write_data_path(TG_FPVOS_VIDEO_FILE, (int)rnd(6));
    write_data_path(TG_FPVOS_CONF_FILE, (int)rnd(6));
    write_data_path(TG_FPVOS_UNIT_FILE, (int)rnd(6));
    write_data_path(TG_FPVOS_STRIPS_TRY_FILE, (int)rnd(6));
}

static void write_unit_blob(const uint8_t air[4], int noisy) {
    char id[9], path[320];
    fpvos_unit_name(air, id);
    assert(snprintf(path, sizeof path, "%s/%s-%s", g_data, TG_FPVOS_UNIT_FILE, id) > 0);
    FILE *f = fopen(path, "wb");
    assert(f);
    for (size_t i = 0; i < FPVOS_UNIT_KEYS; i++) {
        if (noisy && rnd(5) == 0) {
            assert(fprintf(f, "%s=", k_fpvos_unit[i].key) > 0);
            write_noise(f, 30u, 90u, 1, 1);
        } else {
            assert(fprintf(f, "%s=%s\n", k_fpvos_unit[i].key, k_fpvos_unit[i].usual) > 0);
        }
    }
    assert(fprintf(f, "%s=%s\n", TG_FPVOS_POWER_FILE, noisy ? "201" : "101") > 0);
    assert(fprintf(f, "%s=%s\n", TG_FPVOS_VIDEO_FILE, noisy ? "1280x720@90" : "1920x1080@60") > 0);
    assert(fclose(f) == 0);
}

static void wait_writer_done(pid_t w, const uint8_t air[4]) {
    int st = 0;
    assert(w > 0);
    assert(waitpid(w, &st, 0) == w);
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    assert(fpvos_unit_done(air) == 0);
}

/* What run/fpvos/move can have in it. Returns the channel it stands for, -1: none that the list has */
static int write_move(const char *path) {
    static const struct { const char *text; int ch; } k[] = {
        { "23\n", 23 }, { "24", 24 }, { "15\n24\n", 15 }, { "25 and more than the line it is read into can hold\n", 25 },
        { "99\n", -1 }, { "-3\n", -1 }, { "garbage\n", -1 }, { "", -1 }, { "\n23\n", -1 }, { "999999999999999999999999\n", -1 },
    };
    const uint32_t i = rnd((uint32_t)(sizeof k / sizeof *k) + 2u);
    if (i < sizeof k / sizeof *k) {
        put(path, k[i].text);
        return k[i].ch;
    }
    uint8_t blob[300]; /* no number, whatever comes behind */
    const size_t n = 1u + rnd((uint32_t)sizeof blob);
    for (size_t j = 0; j < n; j++) blob[j] = (uint8_t)rnd(256);
    blob[0] = rnd(2) ? 0u : 0xffu;
    put_bytes(path, blob, n);
    return -1;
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
    fpvos_strips_try((int)rnd(6));
    (void)fpvos_strips_tried((int)rnd(6));
    (void)fpvos_strips_tried((int)rnd(6));
    (void)fpvos_ch_load(g_data);
    char move[320];
    assert(snprintf(move, sizeof move, "%s/move_test", g_data) > 0);
    const int to = write_move(move);
    assert(fpvos_ch_file(move) == to);
}

/* Few addresses, so that the mark on file is sometimes this one's, another's, or half changed */
static const uint8_t k_airs[][4] = { { 0xe5, 0x2e, 0xd7, 0x90 }, { 0x01, 0x02, 0x03, 0x04 }, { 0xaa, 0xbb, 0xcc, 0xdd }, { 0x11, 0x22, 0x33, 0x44 } };

static void touch_units(void) {
    for (unsigned i = 0; i < 1u + rnd(3); i++) {
        uint8_t air[4];
        if (rnd(4)) memcpy(air, k_airs[rnd((uint32_t)(sizeof k_airs / sizeof *k_airs))], 4u);
        else for (size_t j = 0; j < 4; j++) air[j] = (uint8_t)rnd(256);
        if (rnd(2) == 0) write_unit_blob(air, 1);
        pid_t w = 0;
        const int u = fpvos_unit_use(air, &w);
        assert(u == 0 || (u == 1 && w > 0));
        if (u == 1) wait_writer_done(w, air);
        else assert(fpvos_unit_done(air) == 0);
    }
}

/* How the stand-in for the receiver ends */
enum { RX_STOPS, RX_CRASHES, RX_MOVES, RX_HEARS_NOTHING, RX_KINDS };

static int env_int(const char *name) {
    const char *s = getenv(name);
    assert(s && *s);
    return atoi(s);
}

static size_t run_file_size(const char *root, const char *name) {
    char path[320];
    struct stat st;
    assert(snprintf(path, sizeof path, "%s/%s", root, name) > 0);
    return stat(path, &st) == 0 ? (size_t)st.st_size : 0u;
}

/* This program as `join --session`. The run directory's "launches" gets the channel of each one, once its command line was found right */
static int join_receiver(int argc, char **argv) {
    assert(argc >= 8);
    assert(!strcmp(argv[1], "join"));
    assert(!strcmp(argv[2], "--session"));
    int has_assets = 0, has_channel = 0, has_live_tx = 0, has_width = 0, has_video = 0, has_quad = 0, has_bind = 0, channel = -1;
    for (int i = 3; i < argc; i++) {
        has_assets |= !strncmp(argv[i], "--assets=", 9);
        if (!strncmp(argv[i], "--channel=", 10)) {
            has_channel = 1;
            channel = atoi(argv[i] + 10);
        }
        has_live_tx |= !strcmp(argv[i], "--live-tx");
        has_width |= !strncmp(argv[i], "--width=auto:", 13);
        has_video |= !strncmp(argv[i], "--video=", 8);
        has_quad |= !strcmp(argv[i], "--quad");
        has_bind |= !strcmp(argv[i], "--bind");
    }
    assert(has_assets && has_channel && has_live_tx && has_width && has_video && has_quad);
    const char *root = getenv("SESSION_RUN");
    assert(root);
    char launches[320], path[320], line[16] = "";
    assert(snprintf(launches, sizeof launches, "%s/launches", root) > 0);
    FILE *f = fopen(launches, "r");
    const int again = f != NULL;
    if (f) {
        assert(fgets(line, sizeof line, f));
        fclose(f);
    }
    const int kind = env_int("SESSION_RX"), to = env_int("SESSION_MOVE_TO"), pairs = env_int("SESSION_PAIRS");
    assert(fpvos_ch_row(channel) >= 0);
    if (again) assert(channel == (kind == RX_MOVES && to >= 0 ? to : atoi(line)));
    /* It binds until an air unit was heard or has taken us */
    assert(has_bind == (env_int("SESSION_BIND") && !(again && (kind == RX_MOVES || pairs))));

    int code = FPVOS_END_STOPPED;
    if (kind == RX_CRASHES) code = 99;
    if (!again && kind == RX_MOVES) {
        char from[320];
        assert(snprintf(from, sizeof from, "%s/move_next", root) > 0);
        assert(snprintf(path, sizeof path, "%s/fpvos/" TG_FPVOS_MOVE_FILE, root) > 0);
        assert(rename(from, path) == 0);
        code = FPVOS_END_MOVED;
    }
    if (!again && kind == RX_HEARS_NOTHING) code = FPVOS_END_NO_AIR_UNIT;
    if (!again && pairs) {
        const uint8_t blob[] = { 0xff, 0, 'p', '\n', 0x80 };
        assert(snprintf(path, sizeof path, "%s/pair", getenv("TG_DATA_DIR")) > 0);
        put_bytes(path, blob, sizeof blob);
    }
    f = fopen(launches, "a");
    assert(f && fprintf(f, "%d\n", channel) == 3 && fclose(f) == 0);
    return code;
}

static unsigned g_cmd_kind[RX_KINDS], g_cmd_moved, g_cmd_not_moved, g_cmd_paired, g_cmd_unpaired;

/* The session and its receivers write to a log in the run directory: show it when they did not do as expected */
static void show_log(void) {
    char path[320], line[256];
    assert(snprintf(path, sizeof path, "%s/fpvos/" TG_FPVOS_LOG_FILE, g_run) > 0);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) fputs(line, stderr);
    if (f) fclose(f);
}

static void set_env_int(const char *name, int v) {
    char text[16];
    snprintf(text, sizeof text, "%d", v);
    assert(setenv(name, text, 1) == 0);
}

/* cmd_session() sends stdout and stderr to the session's log: put them back, and keep sanitizer reports out of it */
static int cmd_session_here(int argc, char **argv) {
    fflush(stdout);
    fflush(stderr);
    const int out = dup(STDOUT_FILENO), err = dup(STDERR_FILENO);
    assert(out >= 0 && err >= 0);
    __sanitizer_set_report_fd((void *)(intptr_t)err);
    const int rc = cmd_session(argc, argv);
    fflush(stdout);
    fflush(stderr);
    assert(dup2(out, STDOUT_FILENO) == STDOUT_FILENO && dup2(err, STDERR_FILENO) == STDERR_FILENO);
    __sanitizer_set_report_fd((void *)(intptr_t)STDERR_FILENO);
    close(out);
    close(err);
    return rc;
}

/* `session --pair`, and only that, binds */
static void run_cmd_session_case(void) {
    static char long_arg[600];
    memset(long_arg, 'p', sizeof long_arg - 1u);
    static const char *const k_args[] = { "--pair", "--pair", "--pair", "--pai", "--pair=", "--pairx", "-pair", "", "--oops" };
    char a0[] = "fpvos_view", a1[] = "session", a2[600], a3[600];
    char *av[5] = { a0, a1, NULL, NULL, NULL };
    const int argc = 2 + (int)rnd(3);
    for (int i = 2; i < argc; i++) {
        const uint32_t k = rnd((uint32_t)(sizeof k_args / sizeof *k_args) + 1u);
        char *to = i == 2 ? a2 : a3;
        snprintf(to, i == 2 ? sizeof a2 : sizeof a3, "%s", k < sizeof k_args / sizeof *k_args ? k_args[k] : long_arg);
        av[i] = to;
    }
    const int pair = argc > 2 && !strcmp(av[2], "--pair");
    const int kind = (int)rnd(RX_KINDS), pairs = kind == RX_HEARS_NOTHING && rnd(2);
    char path[320];
    make_run_root();
    assert(snprintf(path, sizeof path, "%s/move_next", g_run) > 0);
    const int to = write_move(path);
    if (rnd(2)) write_data_path("pair", rnd(2) ? 0 : 5); /* one from before does not count */
    assert(setenv("SESSION_RUN", g_run, 1) == 0);
    set_env_int("SESSION_RX", kind);
    set_env_int("SESSION_MOVE_TO", to);
    set_env_int("SESSION_PAIRS", pairs);
    set_env_int("SESSION_BIND", pair);
    g_stop = 0;
    const int rc = cmd_session_here(argc, av);
    /* A receiver that crashes every time is given up on; the others are started again once */
    const size_t want = kind == RX_CRASHES ? FPVOS_SESSION_FAILS : kind == RX_STOPS ? 1u : 2u, got = run_file_size(g_run, "launches") / 3u;
    if (rc != (kind == RX_CRASHES) || got != want) {
        show_log();
        fprintf(stderr, "session_fuzz: receiver kind %d: session gave %d after %zu good receivers, not %zu\n", kind, rc, got, want);
        abort();
    }
    g_cmd_kind[kind]++;
    if (kind == RX_MOVES && to >= 0) g_cmd_moved++;
    if (kind == RX_MOVES && to < 0) g_cmd_not_moved++;
    if (kind == RX_HEARS_NOTHING && pair && pairs) g_cmd_paired++;
    if (kind == RX_HEARS_NOTHING && pair && !pairs) g_cmd_unpaired++;
}

static void seed_required_paths(void) {
    static const uint8_t air_a[] = { 0x01, 0x02, 0x03, 0x04 };
    static const uint8_t air_b[] = { 0x05, 0x06, 0x07, 0x08 };
    static const uint8_t air_c[] = { 0x11, 0x22, 0x33, 0x44 };
    char path[320];
    pid_t w = 0;
    ar8030_picture_mode mode;
    int32_t want[FPVOS_SETS];

    put(g_settings, "white_balance=Temperature\nwb_kelvin=4300\n");
    fpvos_setting_air_set(want);
    put(g_settings, "white_balance=Temperature\nwb_kelvin=99999\n");
    fpvos_setting_air_set(want);
    put(g_settings, "white_balance=Auto\nwb_kelvin=4300\n");
    fpvos_setting_air_set(want);

    assert(snprintf(path, sizeof path, "%s/" TG_FPVOS_POWER_FILE, g_data) > 0);
    put(path, "501\n");
    (void)fpvos_setting_power();
    put(path, "broken\n");
    put(g_settings, "air_power=Up to 100 mW\n");
    (void)fpvos_setting_power();

    assert(snprintf(path, sizeof path, "%s/" TG_FPVOS_VIDEO_FILE, g_data) > 0);
    put(path, "1280x720@60\n");
    (void)fpvos_setting_video(&mode);
    put(path, "nope\n");
    (void)fpvos_setting_video(&mode);

    fpvos_strips_try(2);
    (void)fpvos_strips_tried(2);
    fpvos_strips_try(0);
    (void)fpvos_strips_tried(4);

    assert(snprintf(path, sizeof path, "%s/" TG_FPVOS_UNIT_FILE, g_data) > 0);
    (void)unlink(path);
    assert(fpvos_unit_use(air_a, &w) == 0);        /* take */
    assert(fpvos_unit_use(air_a, &w) == 0);        /* same */

    write_unit_blob(air_b, 0);
    assert(fpvos_unit_use(air_b, &w) == 1);        /* swap + has_file */
    wait_writer_done(w, air_b);

    char id[9], unit_file[320];
    fpvos_unit_name(air_c, id);
    assert(snprintf(unit_file, sizeof unit_file, "%s/%s-%s", g_data, TG_FPVOS_UNIT_FILE, id) > 0);
    (void)unlink(unit_file);
    assert(fpvos_unit_use(air_c, &w) == 1);        /* swap + no_file */
    wait_writer_done(w, air_c);

    put(path, "01020304 aabbccdd\n");
    assert(fpvos_unit_use(air_b, &w) == 1);        /* load */
    wait_writer_done(w, air_b);

    put(g_settings, "max_bandwidth=20 MHz\nair_power=25 mW\nwhite_balance=Temperature\nwb_kelvin=4300\n");
    put(path, "01020304\n");
    assert(snprintf(path, sizeof path, "%s/" TG_FPVOS_VIDEO_FILE, g_data) > 0);
    put(path, "1920x1080@60\n");
    assert(snprintf(path, sizeof path, "%s/" TG_FPVOS_CONF_FILE, g_data) > 0);
    put(path, "channel=15\n");
}

static void one_round(unsigned mix) {
    write_settings(mix);
    write_data_files();
    touch_settings();
    if ((mix & 7u) == 0u) touch_units();
    if (mix % CMD_EVERY == 0u) run_cmd_session_case();
}

/* A plain check: a mark with two addresses is a change that was cut short */
static void check_mark_two_addresses(void) {
    fpvos_unit_mark m;
    fpvos_unit_mark_read(&m, "01020304 aabbccdd\n");
    assert(m.known && m.changing);
    assert(m.air[0] == 0x01 && m.air[1] == 0x02 && m.air[2] == 0x03 && m.air[3] == 0x04);
    assert(m.next[0] == 0xaa && m.next[1] == 0xbb && m.next[2] == 0xcc && m.next[3] == 0xdd);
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

int main(int argc, char **argv) {
    static const uint32_t k_seeds[] = { 1u, 0xc0ffee00u, 0xdeadbeefu };
    if (argc > 1 && !strcmp(argv[1], "join")) return join_receiver(argc, argv);

    assert(mkdtemp(g_data));
    int fd = mkstemp(g_settings);
    assert(fd >= 0);
    close(fd);
    fd = mkstemp(g_tgd);
    assert(fd >= 0);
    close(fd);
    put(g_tgd,
        "#!/bin/sh\n"
        "[ \"$1 $2 $3\" = 'config set fpvos' ] || exit 3\n"
        "exit 0\n");
    assert(chmod(g_tgd, 0755) == 0);
    assert(setenv("TG_DATA_DIR", g_data, 1) == 0);
    assert(setenv("FPVOS_SETTINGS", g_settings, 1) == 0);
    assert(setenv("FPVOS_TGD", g_tgd, 1) == 0);

    check_mark_two_addresses();
    g_rng = k_seeds[0];
    seed_required_paths();
    fpvos_session_fuzz_reset(); /* what the fixed cases reached does not count */
    for (size_t s = 0; s < sizeof k_seeds / sizeof *k_seeds; s++) {
        g_rng = k_seeds[s];
        for (unsigned r = 0; r < ROUNDS; r++) one_round(r + (unsigned)s);
    }
    assert_hits();
    printf("  receiver stops %u crashes %u moves %u (%u to a channel, %u to none) hears nothing %u (pairing: %u took us, %u did not)\n",
           g_cmd_kind[RX_STOPS], g_cmd_kind[RX_CRASHES], g_cmd_kind[RX_MOVES], g_cmd_moved, g_cmd_not_moved,
           g_cmd_kind[RX_HEARS_NOTHING], g_cmd_paired, g_cmd_unpaired);
    for (int i = 0; i < RX_KINDS; i++) assert(g_cmd_kind[i]);
    assert(g_cmd_moved && g_cmd_not_moved && g_cmd_paired && g_cmd_unpaired);
    puts("session_fuzz: ok");

    for (size_t i = 0; i < g_run_roots_n; i++) rm_rf(g_run_roots[i]);
    rm_rf(g_data);
    rm_rf(g_settings);
    rm_rf(g_tgd);
    return 0;
}
