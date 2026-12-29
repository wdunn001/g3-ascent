/*
 * fpvos_join_parse.h — option and pair-file parsing for fpvos_view join.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_JOIN_PARSE_H
#define FPVOS_JOIN_PARSE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "ar8030_stream.h"
#include "ar8030_tx.h"
#include "fpvos_rate.h"
#include "fpvos_width.h"

#ifdef FPVOS_JOIN_PARSE_COUNTERS
typedef struct {
    unsigned pair_ground;
    unsigned pair_air;
    unsigned pair_bad_line;
    unsigned pair_keep_bind;
    unsigned pair_serial_ok;
    unsigned pair_serial_miss;
    unsigned pair_serial_fail_print;
    unsigned pair_urandom;
    unsigned opt_assets;
    unsigned opt_bind;
    unsigned opt_channel_ok;
    unsigned opt_channel_bad;
    unsigned opt_tx_gain_ok;
    unsigned opt_tx_gain_bad;
    unsigned opt_live;
    unsigned opt_ant_auto;
    unsigned opt_ant_ok;
    unsigned opt_ant_bad;
    unsigned opt_carrier;
    unsigned opt_latency;
    unsigned opt_ul;
    unsigned opt_slots_ok;
    unsigned opt_slots_bad;
    unsigned opt_seconds;
    unsigned opt_mcs_ok;
    unsigned opt_mcs_bad;
    unsigned opt_fem2;
    unsigned opt_rx_off;
    unsigned opt_no_rx_mute;
    unsigned opt_session_token;
    unsigned opt_deferred;
    unsigned opt_unknown;
    unsigned cli_free_run;
    unsigned cli_no_seek;
    unsigned cli_width_auto;
    unsigned cli_width_fixed;
    unsigned cli_width_bad;
    unsigned cli_video_ok;
    unsigned cli_video_bad;
    unsigned cli_free_panel;
    unsigned cli_no_both;
    unsigned cli_quad;
    unsigned cli_region_str;
    unsigned cli_tx_power;
    unsigned cli_tx_cap;
    unsigned cli_tx_rms_ok;
    unsigned cli_tx_rms_bad;
    unsigned cli_no_tx_cal;
    unsigned cli_air_power_ok;
    unsigned cli_air_power_bad;
    unsigned region_ok;
    unsigned region_bad;
} fpvos_join_parse_hit;

void fpvos_join_parse_hit_reset(void);
const fpvos_join_parse_hit *fpvos_join_parse_hits(void);
#else
typedef struct { unsigned _unused; } fpvos_join_parse_hit;
static inline void fpvos_join_parse_hit_reset(void) {}
static inline const fpvos_join_parse_hit *fpvos_join_parse_hits(void) { return NULL; }
#endif

typedef struct {
    int      ok;
    const char *assets;
    int      bind;
    uint8_t  ch;
    uint8_t  gain;
    int      live;
    uint32_t ant;
    double   carrier_hz;
    int32_t  lat;
    double   ul_us;
    uint32_t slots[2];
    uint32_t secs;
    ar8030_s2_rfc_tx_fe_opts fe;
    fpvos_rate rate;
} fpvos_join_args;

typedef struct {
    int      ok;
    int      free_run;
    int      no_seek;
    int      free_panel;
    int      comb_ants;
    int      width_mhz;
    int      width_automatic;
    ar8030_picture_mode video;
    int      have_video;
    const char *reg_str;
    double   tx_pwr_dbm;
    double   tx_cap_dbm;
    float    tx_rms;
    int      do_tx_cal;
    int      air_fixed;
    uint32_t reg_blk;
    int      reg_auto;
    char     reg_cc[4];
} fpvos_join_cli;

void fpvos_join_fill_args(int argc, char **argv, fpvos_join_args *a);
void fpvos_join_parse_cli(int argc, char **argv, fpvos_join_cli *cli);

/* ground_serial_path may be NULL for TG_FPVOS_GROUND_SERIAL_FILE */
void fpvos_join_pair_load(const char *pair_path, const char *ground_serial_path, int bind,
                          uint8_t ground[4], uint8_t air[4], int *have_ground, int *have_air);

/* Same pair-file body as on disk, for fuzz harnesses (fmemopen). */
void fpvos_join_pair_read(FILE *f, const char *ground_serial_path, int bind,
                          uint8_t ground[4], uint8_t air[4], int *have_ground, int *have_air);

#endif /* FPVOS_JOIN_PARSE_H */