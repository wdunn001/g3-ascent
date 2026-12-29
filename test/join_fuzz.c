/*
 * join_fuzz.c — deterministic fuzz of join option and pair-file parsers (ASan + UBSan).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fpvos_join_parse.h"
#include "fpvos_ground.h"
#include "fpvos_tx_pwr.h"
#include "s2_loader.h"
#include "tg_fpvos_contract.h"

#define ROUNDS 12000u
#define PAIR_ROUNDS 8000u

volatile sig_atomic_t g_stop;
uint8_t *fpvos_load_ap_image(size_t *out_len) {
    (void)out_len;
    return NULL;
}
uint8_t *fpvos_load_l1c_image(size_t *out_len) {
    (void)out_len;
    return NULL;
}
int fpvos_radio_load(const s2_load_plan *plan, const volatile int *stop) {
    (void)plan;
    (void)stop;
    return -1;
}
int fpvos_radio_stock(void) { return 0; }

static uint32_t g_rng;

static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return n ? g_rng % n : 0u;
}

static void fill(char *b, size_t n) {
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789_=-:./%xAG ";
    for (size_t i = 0; i + 1 < n; i++) b[i] = alphabet[rnd((uint32_t)sizeof alphabet - 1u)];
    b[n > 0 ? n - 1 : 0] = '\0';
}

static void rnd_hex(char *out, size_t nibbles) {
    static const char hx[] = "0123456789abcdefABCDEF \n\r";
    for (size_t i = 0; i < nibbles; i++) out[i] = hx[rnd((uint32_t)sizeof hx - 1u)];
    out[nibbles] = '\0';
}

/* Heap buffer sized exactly to prefix+value+NUL (ASan redzone after). */
static char *arg_exact(const char *pfx, const char *val, size_t vlen) {
    const size_t plen = strlen(pfx);
    char *p = malloc(plen + vlen + 1u);
    assert(p);
    memcpy(p, pfx, plen);
    if (vlen) memcpy(p + plen, val, vlen);
    p[plen + vlen] = '\0';
    return p;
}

static char *arg_mutated(const char *pfx) {
    char scratch[4096];
    const unsigned kind = rnd(8);
    size_t vlen;
    if (kind == 0) {
        scratch[0] = '\0';
        vlen = 0;
    } else if (kind == 1) {
        vlen = 1u + rnd(64);
        fill(scratch, vlen + 1);
        vlen = strlen(scratch);
    } else if (kind == 2) {
        vlen = 128u + rnd(512);
        if (vlen >= sizeof scratch) vlen = sizeof scratch - 1;
        fill(scratch, vlen + 1);
        vlen = strlen(scratch);
    } else if (kind == 3) {
        vlen = (size_t)snprintf(scratch, sizeof scratch, "%u", rnd(0xffffffffu));
    } else if (kind == 4) {
        vlen = (size_t)snprintf(scratch, sizeof scratch, "0x%lx", (unsigned long)rnd(1u << 16));
    } else if (kind == 5) {
        static const char *samples[] = { "auto", "auto:40", "auto:6", "20", "5", "40", "fcc", "ce", "auto",
                                         "1,2", "bad", "1280x720@60", "01:02", "0xff", "-1", "99" };
        const char *s = samples[rnd((uint32_t)(sizeof samples / sizeof samples[0]))];
        vlen = strlen(s);
        memcpy(scratch, s, vlen + 1);
    } else if (kind == 6) {
        rnd_hex(scratch, 8 + rnd(120));
        vlen = strlen(scratch);
    } else {
        vlen = 1u + rnd((uint32_t)sizeof scratch - 2);
        fill(scratch, vlen + 1);
        if (!rnd(3) && vlen > 2) scratch[rnd((uint32_t)(vlen - 1))] = '\0', vlen = strlen(scratch);
    }
    return arg_exact(pfx, scratch, vlen);
}

static const char *const k_val_pref[] = {
    "--assets=",       "--channel=",       "--tx-gain=",      "--ant=",        "--carrier-hz=",
    "--latency=",      "--ul-us=",         "--slots=",        "--seconds=",    "--mcs=",
    "--fem2=",         "--width=",         "--video=",        "--region=",     "--tx-power=",
    "--tx-cap=",       "--tx-rms=",        "--air-power=",
};

static const char *const k_flags[] = {
    "--bind", "--live-tx", "--rx-off", "--no-rx-mute", "--free-run", "--no-seek", "--free-panel",
    "--no-both", "--quad", "--no-tx-cal", "--session",
};

static char *rnd_option_heap(void) {
    if (!rnd(6)) {
        char buf[64];
        snprintf(buf, sizeof buf, "--%u", (unsigned)rnd(1u << 20));
        return arg_exact("", buf, strlen(buf));
    }
    if (!rnd(3)) {
        const char *f = k_flags[rnd((uint32_t)(sizeof k_flags / sizeof k_flags[0]))];
        return arg_exact(f, "", 0);
    }
    const char *pfx = k_val_pref[rnd((uint32_t)(sizeof k_val_pref / sizeof k_val_pref[0]))];
    return arg_mutated(pfx);
}

static void fuzz_argv(void) {
    char **argv = malloc(48 * sizeof *argv);
    assert(argv);
    unsigned extra = 2u + rnd(32);
    if (extra > 48) extra = 48;
    argv[0] = arg_exact("fpvos_view", "", 0);
    argv[1] = arg_exact("join", "", 0);
    for (unsigned i = 2; i < extra; i++) argv[i] = rnd_option_heap();
    if (extra > 2u && !rnd(40)) {
        free(argv[2]);
        argv[2] = arg_exact("--session", "", 0);
    }

    fpvos_join_args ja = {
        .ok = 1,
        .ch = 3,
        .gain = 0x10,
        .ant = 1,
        .lat = 1000,
        .slots = { 1, 2 },
        .fe.rx_mute = 1,
    };
    (void)fpvos_rate_parse(&ja.rate, "auto");
    fpvos_join_fill_args((int)extra, argv, &ja);
    fpvos_join_cli jc = { .ok = 1, .comb_ants = 2, .reg_str = "auto", .do_tx_cal = 1 };
    fpvos_join_parse_cli((int)extra, argv, &jc);
    for (unsigned i = 0; i < extra; i++) free(argv[i]);
    free(argv);
}

static void make_pair_body(char *body, size_t cap) {
    size_t n = 0;
    const unsigned lines = 1u + rnd(12);
    for (unsigned l = 0; l < lines && n + 4 < cap; l++) {
        const int kind = rnd(7);
        if (kind == 0) {
            char hx[140];
            rnd_hex(hx, 8 + rnd(80));
            n += (size_t)snprintf(body + n, cap - n, "ground %8.8s\n", hx);
        } else if (kind == 1) {
            char hx[140];
            rnd_hex(hx, 8 + rnd(80));
            n += (size_t)snprintf(body + n, cap - n, "air %8.8s\n", hx);
        } else if (kind == 2) {
            const size_t chunk = 20u + rnd(200);
            if (n + chunk + 2 >= cap) break;
            fill(body + n, chunk + 1);
            n += strlen(body + n);
            body[n++] = '\n';
        } else if (kind == 3) {
            n += (size_t)snprintf(body + n, cap - n, "grounds aabbccdd\n");
        } else if (kind == 4) {
            n += (size_t)snprintf(body + n, cap - n, "ground aabbccddee\n");
        } else if (kind == 5) {
            char longline[256];
            fill(longline, sizeof longline);
            n += (size_t)snprintf(body + n, cap - n, "ground %s\n", longline);
        } else {
            char pad[200];
            rnd_hex(pad, 30 + rnd(120));
            n += (size_t)snprintf(body + n, cap - n, "air %s\n", pad);
        }
    }
}

static void fuzz_pair(void) {
    char body[4096];
    make_pair_body(body, sizeof body);
    FILE *f = fmemopen(body, strlen(body), "r");
    assert(f);
    uint8_t ground[4], air[4];
    int hg = 0, ha = 0;
    const int bind = (int)rnd(2);
    char serial_path[128];
    snprintf(serial_path, sizeof serial_path, "/tmp/join_fuzz_serial_%u", (unsigned)g_rng);
    char serial_junk[80];
    FILE *sf = NULL;
    if (!rnd(3)) {
        sf = fopen(serial_path, "w");
        if (sf) {
            if (!rnd(2))
                fprintf(sf, "quiet chip_sn=1a2b3c4d5e6f708134\n");
            else {
                fill(serial_junk, sizeof serial_junk);
                fprintf(sf, "chip_sn=%.*s\n", 18, serial_junk);
            }
            fclose(sf);
            sf = (FILE *)1; /* mark wrote */
        }
    }
    fpvos_join_pair_read(f, rnd(2) && sf ? serial_path : "/no/such/serial", bind, ground, air, &hg, &ha);
    fclose(f);
    if (sf) remove(serial_path);
}

static void regression_pair(void) {
    uint8_t g[4], a[4];
    int hg, ha;
    static const char body_pair_ok[] = "ground aabbccdd\nair 11223344\n";
    FILE *f = fmemopen((void *)body_pair_ok, sizeof body_pair_ok - 1u, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 0, g, a, &hg, &ha);
    fclose(f);
    assert(hg && ha);
    assert(g[0] == 0xaa && a[3] == 0x44);

    f = fmemopen((void *)"ground aabbccdd\n", 17, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 1, g, a, &hg, &ha);
    fclose(f);
    assert(hg && !ha);

    const unsigned bad0 = fpvos_join_parse_hits()->pair_bad_line;
    f = fmemopen((void *)"not_a_line\nunknown ee1100aa\n", 26, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 1, g, a, &hg, &ha);
    fclose(f);
    assert(!ha);
    assert(fpvos_join_parse_hits()->pair_bad_line >= bad0 + 2u);
}

static void coverage_pair(void) {
    uint8_t g[4], a[4];
    int hg, ha;
    const char *spath = "/tmp/join_fuzz_cov_serial";

    FILE *f = fmemopen((void *)"ground aabbccdd\n", 17, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 0, g, a, &hg, &ha);
    fclose(f);

    f = fopen(spath, "w");
    assert(f);
    fprintf(f, "chip_sn=1a2b3c4d5e6f708134\n");
    fclose(f);
    fpvos_join_pair_read(NULL, spath, 1, g, a, &hg, &ha);
    remove(spath);

    f = fmemopen((void *)"ground 11223344\n", 17, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 1, g, a, &hg, &ha);
    fclose(f);

    f = fmemopen((void *)"junk\n", 5, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 1, g, a, &hg, &ha);
    fclose(f);

    char longbody[] = "ground aabbccdd followed by much more than sixty-four bytes on this single line xx\nair 55667788\n";
    f = fmemopen(longbody, sizeof longbody - 1, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 0, g, a, &hg, &ha);
    fclose(f);
}

static void coverage_argv(void) {
    char *argv[] = {
        "fpvos_view", "join", "--session",     "--assets=/cov",     "--bind",
        "--channel=0", "--channel=99", "--tx-gain=0x10", "--tx-gain=0xff",
        "--live-tx", "--ant=auto", "--ant=1", "--ant=9",     "--carrier-hz=0",
        "--latency=1", "--ul-us=1", "--slots=1,2", "--slots=bad", "--seconds=1",
        "--mcs=6", "--mcs=zz", "--fem2=01:02", "--rx-off", "--no-rx-mute",
        "--width=auto:40", "--width=20", "--width=99", "--video=1280x720@60", "--video=0x0@0",
        "--free-run", "--no-seek", "--free-panel", "--no-both", "--quad",
        "--region=ce", "--tx-power=10", "--tx-cap=10", "--tx-rms=100", "--tx-rms=1", "--no-tx-cal",
        "--air-power=20", "--air-power=3", "--not-known",
    };
    const int argc = (int)(sizeof argv / sizeof argv[0]);
    fpvos_join_args ja = { .ok = 1, .ch = 3, .gain = 0x10, .ant = 1, .fe.rx_mute = 1 };
    (void)fpvos_rate_parse(&ja.rate, "auto");
    fpvos_join_fill_args(argc, argv, &ja);
    fpvos_join_cli jc = { .ok = 1, .comb_ants = 2, .reg_str = "auto", .do_tx_cal = 1 };
    fpvos_join_parse_cli(argc, argv, &jc);

    char *reg_ok[] = { "fpvos_view", "join", "--region=fcc" };
    fpvos_join_cli jr = { .ok = 1, .reg_str = "auto" };
    fpvos_join_parse_cli(3, reg_ok, &jr);
    char *reg_bad[] = { "fpvos_view", "join", "--region=zz" };
    fpvos_join_cli jb = { .ok = 1, .reg_str = "auto" };
    fpvos_join_parse_cli(3, reg_bad, &jb);
}

static void regression_argv(void) {
    char *argv[] = { "fpvos_view", "join", "--assets=/d", "--width=auto:20", "--region=fcc", "--mcs=auto:6" };
    fpvos_join_args ja = { .ok = 1, .fe.rx_mute = 1 };
    (void)fpvos_rate_parse(&ja.rate, "auto");
    fpvos_join_fill_args(6, argv, &ja);
    assert(ja.ok && ja.assets && !strcmp(ja.assets, "/d"));
    fpvos_join_cli jc = { .ok = 1, .reg_str = "auto" };
    fpvos_join_parse_cli(6, argv, &jc);
    assert(jc.ok && jc.width_mhz == 20 && jc.width_automatic);
    assert(jc.reg_blk == FPVOS_TX_REGION_FCC);

    char *argv2[] = { "fpvos_view", "join", "--width=auto:40", "--width=20" };
    fpvos_join_cli jc2 = { .ok = 1, .reg_str = "auto", .width_automatic = 1 };
    fpvos_join_parse_cli(4, argv2, &jc2);
    assert(jc2.ok && jc2.width_mhz == 20 && !jc2.width_automatic);

    char *argv3[] = { "fpvos_view", "join", "--width=auto:5", "--width=5" };
    fpvos_join_cli jc3 = { .ok = 1, .reg_str = "auto", .width_automatic = 1 };
    fpvos_join_parse_cli(4, argv3, &jc3);
    assert(jc3.ok && jc3.width_mhz == 5 && !jc3.width_automatic);
}

#define NEED(H) assert((H) && "fuzz never reached " #H)

int main(void) {
    g_rng = 0xa0a0f00du;
    fpvos_join_parse_hit_reset();
    regression_pair();
    regression_argv();
    coverage_pair();
    coverage_argv();
    /* Prove deep paths are reached by fuzz rounds, not by hand-written vectors. */
    fpvos_join_parse_hit_reset();
    for (unsigned i = 0; i < PAIR_ROUNDS; i++) fuzz_pair();
    for (unsigned i = 0; i < ROUNDS; i++) fuzz_argv();
    const fpvos_join_parse_hit *h = fpvos_join_parse_hits();
    assert(h);
    printf("join_fuzz: pair g %u air %u bad %u bind %u serial_ok %u miss %u fail %u urandom %u\n", h->pair_ground,
           h->pair_air, h->pair_bad_line, h->pair_keep_bind, h->pair_serial_ok, h->pair_serial_miss,
           h->pair_serial_fail_print, h->pair_urandom);
    printf("join_fuzz: opt ant %u/%u/%u slots %u/%u fem2 %u deferred %u\n", h->opt_ant_auto, h->opt_ant_ok,
           h->opt_ant_bad, h->opt_slots_ok, h->opt_slots_bad, h->opt_fem2, h->opt_deferred);
    printf("join_fuzz: cli tx_rms %u/%u air_pwr %u/%u free %u seek %u panel %u both %u quad %u\n", h->cli_tx_rms_ok,
           h->cli_tx_rms_bad, h->cli_air_power_ok, h->cli_air_power_bad, h->cli_free_run, h->cli_no_seek,
           h->cli_free_panel, h->cli_no_both, h->cli_quad);
    NEED(h->pair_ground);
    NEED(h->pair_air);
    NEED(h->pair_bad_line);
    NEED(h->pair_keep_bind);
    NEED(h->pair_serial_ok);
    NEED(h->pair_serial_miss);
    NEED(h->pair_serial_fail_print);
    NEED(h->pair_urandom);
    NEED(h->opt_assets);
    NEED(h->opt_bind);
    NEED(h->opt_channel_ok);
    NEED(h->opt_channel_bad);
    NEED(h->opt_tx_gain_ok);
    NEED(h->opt_tx_gain_bad);
    NEED(h->opt_live);
    NEED(h->opt_ant_auto);
    NEED(h->opt_ant_ok);
    NEED(h->opt_ant_bad);
    NEED(h->opt_carrier);
    NEED(h->opt_latency);
    NEED(h->opt_ul);
    NEED(h->opt_slots_ok);
    NEED(h->opt_slots_bad);
    NEED(h->opt_seconds);
    NEED(h->opt_mcs_ok);
    NEED(h->opt_mcs_bad);
    NEED(h->opt_fem2);
    NEED(h->opt_rx_off);
    NEED(h->opt_no_rx_mute);
    NEED(h->opt_session_token);
    NEED(h->opt_deferred);
    NEED(h->opt_unknown);
    NEED(h->cli_free_run);
    NEED(h->cli_no_seek);
    NEED(h->cli_width_auto);
    NEED(h->cli_width_fixed);
    NEED(h->cli_width_bad);
    NEED(h->cli_video_ok);
    NEED(h->cli_video_bad);
    NEED(h->cli_free_panel);
    NEED(h->cli_no_both);
    NEED(h->cli_quad);
    NEED(h->cli_region_str);
    NEED(h->cli_tx_power);
    NEED(h->cli_tx_cap);
    NEED(h->cli_tx_rms_ok);
    NEED(h->cli_tx_rms_bad);
    NEED(h->cli_no_tx_cal);
    NEED(h->cli_air_power_ok);
    NEED(h->cli_air_power_bad);
    NEED(h->region_ok);
    NEED(h->region_bad);
    puts("join_fuzz: ok");
    return 0;
}