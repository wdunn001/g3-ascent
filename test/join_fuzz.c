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
    static const char hx[] = "0123456789abcdefABCDEF ";
    for (size_t i = 0; i < nibbles; i++) out[i] = hx[rnd((uint32_t)sizeof hx - 1u)];
    out[nibbles] = '\0';
}

static char *rnd_option(char *buf, size_t cap) {
    static const char *opts[] = {
        "--assets=/tmp/x", "--bind", "--channel=0", "--channel=99", "--tx-gain=0x10", "--tx-gain=0x41",
        "--live-tx", "--ant=auto", "--ant=3", "--ant=9", "--carrier-hz=-123", "--latency=5000",
        "--ul-us=3285", "--slots=1,2", "--slots=bad", "--seconds=3", "--mcs=6", "--mcs=bogus",
        "--fem2=01:02", "--rx-off", "--no-rx-mute", "--session", "--free-run", "--no-seek",
        "--width=20", "--width=auto:40", "--width=0", "--video=1280x720@60", "--video=1x1@0",
        "--free-panel", "--no-both", "--quad", "--region=ce", "--region=auto", "--region=qq",
        "--tx-power=20", "--tx-cap=25", "--tx-rms=500", "--tx-rms=0", "--no-tx-cal", "--air-power=20",
        "--air-power=5", "--not-an-option",
    };
    const char *base = opts[rnd((uint32_t)(sizeof opts / sizeof opts[0]))];
    if (!rnd(4)) {
        snprintf(buf, cap, "%s", base);
        return buf;
    }
    snprintf(buf, cap, "--%u", (unsigned)rnd(1u << 20));
    return buf;
}

static void fuzz_argv(void) {
    char pool[4096];
    char *argv[48];
    argv[0] = "fpvos_view";
    argv[1] = "join";
    const unsigned extra = 2u + rnd(32);
    size_t at = 0;
    for (unsigned i = 2; i < extra; i++) {
        assert(at < sizeof pool - 128);
        argv[i] = pool + at;
        rnd_option(argv[i], sizeof pool - at);
        at += strlen(argv[i]) + 1u;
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
    (void)ja;
    (void)jc;
}

static void make_pair_body(char *body, size_t cap) {
    size_t n = 0;
    const unsigned lines = 1u + rnd(12);
    for (unsigned l = 0; l < lines && n + 80 < cap; l++) {
        const int kind = rnd(5);
        if (kind == 0) {
            char hx[12];
            rnd_hex(hx, 8);
            n += (size_t)snprintf(body + n, cap - n, "ground %8s\n", hx);
        } else if (kind == 1) {
            char hx[12];
            rnd_hex(hx, 8);
            n += (size_t)snprintf(body + n, cap - n, "air %8s\n", hx);
        } else if (kind == 2) {
            fill(body + n, 40);
            n += strlen(body + n);
            body[n++] = '\n';
        } else if (kind == 3) {
            n += (size_t)snprintf(body + n, cap - n, "grounds aabbccdd\n");
        } else {
            n += (size_t)snprintf(body + n, cap - n, "ground aabbccddee\n");
        }
    }
}

static void fuzz_pair(void) {
    char body[2048];
    make_pair_body(body, sizeof body);
    FILE *f = fmemopen(body, strlen(body), "r");
    assert(f);
    uint8_t ground[4], air[4];
    int hg = 0, ha = 0;
    const int bind = (int)rnd(2);
    char serial_path[128];
    snprintf(serial_path, sizeof serial_path, "/tmp/join_fuzz_serial_%u", (unsigned)g_rng);
    FILE *sf = NULL;
    if (!rnd(3)) {
        sf = fopen(serial_path, "w");
        if (sf) {
            if (!rnd(2))
                fprintf(sf, "quiet chip_sn=1a2b3c4d5e6f708134\n");
            else
                fill(body, 60), fprintf(sf, "chip_sn=%.*s\n", 18, body);
            fclose(sf);
        }
    }
    fpvos_join_pair_read(f, rnd(2) && sf ? serial_path : "/no/such/serial", bind, ground, air, &hg, &ha);
    fclose(f);
    if (sf) remove(serial_path);
}

static void regression_pair(void) {
    uint8_t g[4], a[4];
    int hg, ha;
    FILE *f = fmemopen((void *)"ground aabbccdd\nair 11223344\n", 31, "r");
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

    f = fmemopen((void *)"not_a_line\nunknown ee1100aa\n", 26, "r");
    assert(f);
    fpvos_join_pair_read(f, "/no/such", 1, g, a, &hg, &ha);
    fclose(f);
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
}

#define NEED(H) assert((H) && "fuzz never reached " #H)

int main(void) {
    g_rng = 0xa0a0f00du;
    fpvos_join_parse_hit_reset();
    regression_pair();
    regression_argv();
    fpvos_join_parse_hit_reset();
    for (unsigned i = 0; i < PAIR_ROUNDS; i++) fuzz_pair();
    for (unsigned i = 0; i < ROUNDS; i++) fuzz_argv();
    const fpvos_join_parse_hit *h = fpvos_join_parse_hits();
    assert(h);
    printf("join_fuzz: pair g %u air %u bad %u bind %u serial %u urandom %u\n", h->pair_ground, h->pair_air,
           h->pair_bad_line, h->pair_keep_bind, h->pair_serial_ok, h->pair_urandom);
    printf("join_fuzz: opt mcs %u/%u gain %u/%u ch %u/%u unknown %u\n", h->opt_mcs_ok, h->opt_mcs_bad, h->opt_tx_gain_ok,
           h->opt_tx_gain_bad, h->opt_channel_ok, h->opt_channel_bad, h->opt_unknown);
    printf("join_fuzz: cli width %u/%u video %u/%u region %u/%u\n", h->cli_width_fixed, h->cli_width_auto,
           h->cli_video_ok, h->cli_video_bad, h->region_ok, h->region_bad);
    NEED(h->pair_ground);
    NEED(h->pair_air);
    NEED(h->pair_bad_line);
    NEED(h->pair_keep_bind);
    NEED(h->opt_assets);
    NEED(h->opt_bind);
    NEED(h->opt_mcs_ok);
    NEED(h->opt_mcs_bad);
    NEED(h->opt_tx_gain_ok);
    NEED(h->opt_tx_gain_bad);
    NEED(h->opt_channel_ok);
    NEED(h->opt_channel_bad);
    NEED(h->opt_unknown);
    NEED(h->cli_width_fixed);
    NEED(h->cli_width_auto);
    NEED(h->cli_video_ok);
    NEED(h->cli_video_bad);
    NEED(h->region_ok);
    NEED(h->region_bad);
    puts("join_fuzz: ok");
    return 0;
}