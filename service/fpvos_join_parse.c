/*
 * fpvos_join_parse.c — option and pair-file parsing for fpvos_view join.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fpvos_join_parse.h"
#include "fpvos_ground.h"
#include "fpvos_tx_cal.h"
#include "open8030_mac.h"
#include "tg_fpvos_contract.h"

#ifdef FPVOS_JOIN_PARSE_COUNTERS
static fpvos_join_parse_hit g_hit;

void fpvos_join_parse_hit_reset(void) { memset(&g_hit, 0, sizeof g_hit); }
const fpvos_join_parse_hit *fpvos_join_parse_hits(void) { return &g_hit; }
#define HIT(F) (g_hit.F++)
#else
#define HIT(F) ((void)0)
#endif

static int ground_from_file(const char *path, uint8_t ground[4]) {
    char line[4096];
    FILE *f = fopen(path, "r");
    const int ok = f && fgets(line, sizeof line, f) && fpvos_ground_from_cmdline(line, TG_FPVOS_GROUND_SERIAL_KEY, ground) == 0;
    if (f) fclose(f);
    return ok ? 0 : -1;
}

void fpvos_join_pair_read(FILE *f, const char *ground_serial_path, int bind,
                          uint8_t ground[4], uint8_t air[4], int *have_ground, int *have_air) {
    char line[64], name[8];
    unsigned v[4];
    *have_ground = *have_air = 0;
    const char *spath = ground_serial_path ? ground_serial_path : TG_FPVOS_GROUND_SERIAL_FILE;
    while (f && fgets(line, sizeof line, f)) {
        if (sscanf(line, "%7s %2x%2x%2x%2x", name, &v[0], &v[1], &v[2], &v[3]) != 5) {
            HIT(pair_bad_line);
            continue;
        }
        uint8_t *to = !strcmp(name, "ground") ? ground : !strcmp(name, "air") ? air : NULL;
        if (!to) {
            HIT(pair_bad_line);
            continue;
        }
        for (int i = 0; i < 4; i++) to[i] = (uint8_t)v[i];
        if (to == ground) {
            HIT(pair_ground);
            *have_ground = 1;
        } else {
            HIT(pair_air);
            *have_air = 1;
        }
    }
    if (*have_ground && !bind) {
        HIT(pair_keep_bind);
        return;
    }
    if (ground_from_file(spath, ground) == 0) {
        HIT(pair_serial_ok);
        *have_ground = 1;
        *have_air = 0;
        return;
    }
    HIT(pair_serial_miss);
    printf("join: these goggles have no serial to make an address from\n");
    if (*have_ground) {
        HIT(pair_serial_fail_print);
        return;
    }
    f = fopen("/dev/urandom", "rb");
    *have_ground = f && fread(ground, 1u, 4u, f) == 4u;
    if (f) fclose(f);
    if (*have_ground) HIT(pair_urandom);
    *have_air = 0;
}

void fpvos_join_pair_load(const char *pair_path, const char *ground_serial_path, int bind,
                          uint8_t ground[4], uint8_t air[4], int *have_ground, int *have_air) {
    FILE *f = pair_path ? fopen(pair_path, "r") : NULL;
    fpvos_join_pair_read(f, ground_serial_path, bind, ground, air, have_ground, have_air);
    if (f) fclose(f);
}

void fpvos_join_fill_args(int argc, char **argv, fpvos_join_args *a) {
    for (int i = 2; i < argc; i++) {
        const char *x = argv[i];
        if (!strncmp(x, "--assets=", 9)) {
            HIT(opt_assets);
            a->assets = x + 9;
        } else if (!strcmp(x, "--bind")) {
            HIT(opt_bind);
            a->bind = 1;
        } else if (!strncmp(x, "--channel=", 10)) {
            int v = atoi(x + 10);
            if (v >= 0 && v < (int)OPEN8030_CHANNEL_COUNT) {
                HIT(opt_channel_ok);
                a->ch = (uint8_t)v;
            } else {
                HIT(opt_channel_bad);
                a->ok = 0;
            }
        } else if (!strncmp(x, "--tx-gain=", 10)) {
            unsigned long g = strtoul(x + 10, NULL, 0);
            if (g > 0xffu || !ar8030_s2_tx_gain_is_safe((uint8_t)g)) {
                HIT(opt_tx_gain_bad);
                fprintf(stderr, "join: unsafe --tx-gain=0x%lx rejected (allowed 0x%02x..0x%02x)\n",
                        g, AR8030_S2_TX_GAIN_SAFE_MIN, AR8030_S2_TX_GAIN_SAFE_MAX);
                a->ok = 0;
            } else {
                HIT(opt_tx_gain_ok);
                a->gain = (uint8_t)g;
            }
        } else if (!strcmp(x, "--live-tx")) {
            HIT(opt_live);
            a->live = 1;
        } else if (!strncmp(x, "--ant=", 6)) {
            if (!strcmp(x + 6, "auto")) {
                HIT(opt_ant_auto);
                a->ant = 0xffu;
            } else if (atoi(x + 6) >= 0 && atoi(x + 6) < 4) {
                HIT(opt_ant_ok);
                a->ant = (uint32_t)atoi(x + 6);
            } else {
                HIT(opt_ant_bad);
                a->ok = 0;
            }
        } else if (!strncmp(x, "--carrier-hz=", 13)) {
            HIT(opt_carrier);
            a->carrier_hz = atof(x + 13);
        } else if (!strncmp(x, "--latency=", 10)) {
            HIT(opt_latency);
            a->lat = (int32_t)strtol(x + 10, NULL, 0);
        } else if (!strncmp(x, "--ul-us=", 8)) {
            HIT(opt_ul);
            a->ul_us = atof(x + 8);
        } else if (!strncmp(x, "--slots=", 8)) {
            char *e = NULL;
            a->slots[0] = (uint32_t)strtoul(x + 8, &e, 0);
            if (e && *e == ',') {
                HIT(opt_slots_ok);
                a->slots[1] = (uint32_t)strtoul(e + 1, NULL, 0);
            } else {
                HIT(opt_slots_bad);
                a->ok = 0;
            }
        } else if (!strncmp(x, "--seconds=", 10)) {
            HIT(opt_seconds);
            a->secs = (uint32_t)strtoul(x + 10, NULL, 0);
        } else if (!strncmp(x, "--mcs=", 6)) {
            if (fpvos_rate_parse(&a->rate, x + 6) != 0) {
                HIT(opt_mcs_bad);
                fprintf(stderr, "join: --mcs=-1|0|3|5|6|8|10|auto[:MAX]\n");
                a->ok = 0;
            } else {
                HIT(opt_mcs_ok);
            }
        } else if (!strncmp(x, "--fem2=", 7)) {
            unsigned t2 = 0, r2 = 0;
            if (sscanf(x + 7, "%x:%x", &t2, &r2) == 2 && t2 <= 0xffu && r2 <= 0xffu) {
                HIT(opt_fem2);
                a->fe.fem_bank2_en = 1u;
                a->fe.fem_bank2_tx = (uint8_t)t2;
                a->fe.fem_bank2_rx = (uint8_t)r2;
            }
        } else if (!strcmp(x, "--rx-off")) {
            HIT(opt_rx_off);
            a->fe.rx_off = 1u;
        } else if (!strcmp(x, "--no-rx-mute")) {
            HIT(opt_no_rx_mute);
            a->fe.rx_mute = 0u;
        } else if (i == 2 && !strcmp(x, "--session")) {
            HIT(opt_session_token);
        } else if (!strcmp(x, "--free-run") || !strcmp(x, "--no-seek") || !strcmp(x, "--no-both") ||
                 !strncmp(x, "--width=", 8) || !strncmp(x, "--video=", 8) || !strcmp(x, "--free-panel") ||
                 !strcmp(x, "--quad") || !strncmp(x, "--region=", 9) || !strncmp(x, "--tx-power=", 11) ||
                 !strncmp(x, "--tx-cap=", 9) || !strncmp(x, "--air-power=", 12) || !strncmp(x, "--tx-rms=", 9) ||
                 !strcmp(x, "--no-tx-cal")) {
            HIT(opt_deferred);
        } else {
            HIT(opt_unknown);
            fprintf(stderr, "join: unknown option %s\n", x);
            a->ok = 0;
        }
    }
}

void fpvos_join_parse_cli(int argc, char **argv, fpvos_join_cli *cli) {
    for (int i = 2; i < argc; i++) {
        const char *x = argv[i];
        if (!strcmp(x, "--free-run")) {
            HIT(cli_free_run);
            cli->free_run = 1;
        } else if (!strcmp(x, "--no-seek")) {
            HIT(cli_no_seek);
            cli->no_seek = 1;
        } else if (!strncmp(x, "--width=", 8)) {
            const int automatic = !strncmp(x + 8, "auto:", 5);
            const int most = fpvos_width_parse(x + (automatic ? 13 : 8));
            if (!most) {
                HIT(cli_width_bad);
                cli->ok = 0;
            } else if (automatic) {
                HIT(cli_width_auto);
                cli->width_automatic = 1;
                cli->width_mhz = most;
            } else {
                HIT(cli_width_fixed);
                cli->width_automatic = 0;
                cli->width_mhz = most;
            }
        } else if (!strncmp(x, "--video=", 8)) {
            ar8030_picture_mode *m = &cli->video;
            if (sscanf(x + 8, "%ux%u@%u", &m->width, &m->height, &m->fps) != 3 || m->width < 320u ||
                m->width > 1920u || m->width % 2u || m->height < 240u || m->height > 1080u || m->height % 2u ||
                m->fps < 1u || m->fps > 255u) {
                HIT(cli_video_bad);
                cli->ok = 0;
            } else {
                HIT(cli_video_ok);
                cli->have_video = 1;
            }
        } else if (!strcmp(x, "--free-panel")) {
            HIT(cli_free_panel);
            cli->free_panel = 1;
        } else if (!strcmp(x, "--no-both")) {
            HIT(cli_no_both);
            cli->comb_ants = 1;
        } else if (!strcmp(x, "--quad")) {
            HIT(cli_quad);
            cli->comb_ants = 4;
        } else if (!strncmp(x, "--region=", 9)) {
            HIT(cli_region_str);
            cli->reg_str = x + 9;
        } else if (!strncmp(x, "--tx-power=", 11)) {
            HIT(cli_tx_power);
            cli->tx_pwr_dbm = atof(x + 11);
        } else if (!strncmp(x, "--tx-cap=", 9)) {
            HIT(cli_tx_cap);
            cli->tx_cap_dbm = atof(x + 9);
        } else if (!strncmp(x, "--tx-rms=", 9)) {
            float rms = (float)atof(x + 9);
            if (rms >= 20.0f && rms <= 2000.0f) {
                HIT(cli_tx_rms_ok);
                cli->tx_rms = rms;
            } else {
                HIT(cli_tx_rms_bad);
                cli->ok = 0;
            }
        } else if (!strcmp(x, "--no-tx-cal")) {
            HIT(cli_no_tx_cal);
            cli->do_tx_cal = 0;
        } else if (!strncmp(x, "--air-power=", 12)) {
            cli->air_fixed = atoi(x + 12);
            if (cli->air_fixed < 13 || cli->air_fixed > 26) {
                HIT(cli_air_power_bad);
                cli->ok = 0;
            } else {
                HIT(cli_air_power_ok);
            }
        }
    }
    if (fpvos_tx_parse_region(cli->reg_str, &cli->reg_blk, &cli->reg_auto, cli->reg_cc) != 0) {
        HIT(region_bad);
        fprintf(stderr, "join: invalid --region=%s (use auto|ce|fcc|0..14)\n", cli->reg_str);
        cli->ok = 0;
    } else {
        HIT(region_ok);
    }
}