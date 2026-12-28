/*
 * fpvos_txlimits_test.c — Exhaustive host proofs for Goggles 3 transmit safety limits:
 * power solver clamps & region tables, RFIC gain/SPI gates, burst duration caps, duty-cycle
 * guard, calibration/thermal refusal, and that the no-op bank-select programs pass the safety predicate.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <signal.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "ar8030_tx.h"
#include "fpvos_l1c_lite.h"
#include "fpvos_tx_cal.h"
#include "fpvos_tx_pwr.h"
#include "fpvos_tx_sched.h"
#include "s2_loader.h"
#include "tg_fpvos_contract.h"

volatile sig_atomic_t g_stop = 0;
uint8_t *fpvos_load_ap_image(size_t *out_len) { (void)out_len; return NULL; }
uint8_t *fpvos_load_l1c_image(size_t *out_len) { (void)out_len; return NULL; }
int fpvos_radio_load(const s2_load_plan *plan, const volatile int *stop) { (void)plan; (void)stop; return -1; }
int fpvos_radio_stock(void) { return 0; }

static int g_fail;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                                             \
        }                                                                         \
    } while (0)

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void make_synthetic_blobs(uint8_t pwr[8192], uint8_t rf[10240], uint8_t amt[24576],
                                 int8_t b4_cap_hdb) {
    memset(pwr, 0, 8192u);
    memset(rf, 0, 10240u);
    memset(amt, 0, 24576u);

    for (uint32_t m = 0u; m < 10u; m++) {
        for (uint32_t c = 0u; c < 255u; c++) pwr[FPVOS_TX_PWR_B3_OFF + m * 255u + c] = 36u;
        for (uint32_t c = 0u; c < 150u; c++) pwr[FPVOS_TX_PWR_B4_OFF + m * 150u + c] = (uint8_t)b4_cap_hdb;
        pwr[FPVOS_TX_PWR_B4_OFF + m * 150u + 0u]   = 0x9cu;
        pwr[FPVOS_TX_PWR_B4_OFF + m * 150u + 120u] = 0x9cu;
        for (uint32_t c = 0u; c < 50u; c++) pwr[FPVOS_TX_PWR_B5_OFF + m * 50u + c] = 32u;
    }

    for (uint32_t b = 3u; b <= 5u; b++) {
        rf[FPVOS_TX_RFNV_ANT_OFF + b * 8u + 0u] = (uint8_t)(int8_t)(-4);
        rf[FPVOS_TX_RFNV_ANT_OFF + b * 8u + 1u] = (uint8_t)(int8_t)(0);
        rf[FPVOS_TX_RFNV_ANT_OFF + b * 8u + 2u] = (uint8_t)(int8_t)(+4);
        rf[FPVOS_TX_RFNV_ANT_OFF + b * 8u + 3u] = (uint8_t)(int8_t)(-2);
        uint8_t *gtbl = rf + FPVOS_TX_RFNV_GAIN_TBL + b * 0x13cu;
        for (uint32_t i = 0u; i < 79u; i++) {
            uint32_t rfic  = 0xc0u - (i * (0xc0u - 0x04u)) / 78u;
            uint32_t shift = (i < 60u) ? 0u : ((i < 70u) ? 1u : 2u);
            wr32(gtbl + i * 4u, (shift << 28) | rfic);
        }
        rf[FPVOS_TX_RFNV_TEMP_EN + b] = 1u;
        for (uint32_t i = 0u; i < 23u; i++) {
            int8_t dt_c = (int8_t)(-50 + (int)i * 5);
            int8_t dhdb = (int8_t)(((int)i - 10) / 2);
            rf[FPVOS_TX_RFNV_TEMP_CURVE + b * 46u + i * 2u + 0u] = (uint8_t)dt_c;
            rf[FPVOS_TX_RFNV_TEMP_CURVE + b * 46u + i * 2u + 1u] = (uint8_t)dhdb;
        }
    }

    amt[FPVOS_TX_AMT_FLAGS_OFF] = 0x80u;
    for (uint32_t b = 3u; b <= 5u; b++) {
        for (uint32_t a = 0u; a < 4u; a++) {
            amt[FPVOS_TX_AMT_STEP_BASE + b * 8u + a] = 20u;
            amt[FPVOS_TX_AMT_TEMP_BASE + b * 16u + a * 2u + 0u] = 25u;
            amt[FPVOS_TX_AMT_TEMP_BASE + b * 16u + a * 2u + 1u] = 1u;
        }
    }
    for (uint32_t a = 0u; a < 4u; a++) {
        for (uint32_t i = 0u; i < 75u; i++) {
            amt[FPVOS_TX_AMT_B4_CAL_BASE + a * 75u + i] = (uint8_t)(int8_t)((int)(i / 10u) - 3);
        }
    }
}

static int32_t oracle_eff_cap(int8_t reg_cap, int mimo, int throttle, int32_t ucap_hdb) {
    int32_t cap = (int32_t)reg_cap;
    if (reg_cap == FPVOS_TX_PWR_FORBIDDEN || reg_cap < -20) return cap;
    if (mimo) cap -= 6;
    if (throttle) cap -= 12;
    if (ucap_hdb < FPVOS_TX_MIN_PWR_HDB) ucap_hdb = FPVOS_TX_MIN_PWR_HDB;
    if (ucap_hdb > FPVOS_TX_MAX_CAP_HDB) ucap_hdb = FPVOS_TX_MAX_CAP_HDB;
    if (cap > ucap_hdb) cap = ucap_hdb;
    return cap;
}

static void test_contract_constants(void) {
    CHECK(FPVOS_TX_DUTY_MAX_TICKS == TG_S2DSP_TX_DUTY_MAX_TICKS);
    CHECK(FPVOS_L1C_MAX_BURST_TICKS == AR8030_S2_MAX_TX_BURST_TICKS);
    CHECK(AR8030_S2_MAX_TX_BURST_TICKS == (uint32_t)(TG_S2DSP_MAX_TX_BURST_US * 122880.0 / 1000.0 + 0.5));
    CHECK(FPVOS_TX_DEFAULT_CAP_HDB == (int8_t)TG_S2DSP_TX_PWR_DEFAULT_CAP_HDB);
    CHECK(FPVOS_TX_MAX_CAP_HDB == (int8_t)TG_S2DSP_TX_PWR_MAX_CAP_HDB);
    CHECK(FPVOS_SCHED_TX_GAIN_MAX == AR8030_S2_TX_GAIN_SAFE_MAX);
    CHECK(TG_S2DSP_TX_SAFE_GAIN_MAX == 3); /* ANT0..3 only */
}

static void test_region_mapping_and_fallback(void) {
    static const char *fcc[] = { "US", "us", "Ca", "CA", "PR", "pr", "uS", "cA" };
    for (size_t i = 0u; i < sizeof fcc / sizeof fcc[0]; i++)
        CHECK(fpvos_tx_region_from_cc(fcc[i]) == FPVOS_TX_REGION_FCC);
    CHECK(fpvos_tx_region_from_cc("DE") == FPVOS_TX_REGION_CE);
    CHECK(fpvos_tx_region_from_cc("XX") == FPVOS_TX_REGION_CE);
    CHECK(fpvos_tx_region_from_cc(NULL) == FPVOS_TX_REGION_CE);
    CHECK(fpvos_tx_region_from_cc("U") == FPVOS_TX_REGION_CE);
    CHECK(fpvos_tx_region_from_cc("USA") == FPVOS_TX_REGION_CE);

    for (char c0 = 'A'; c0 <= 'Z'; c0++) {
        for (char c1 = 'A'; c1 <= 'Z'; c1++) {
            char cc[3] = { c0, c1, 0 };
            uint32_t r = fpvos_tx_region_from_cc(cc);
            CHECK(r == FPVOS_TX_REGION_FCC || r == FPVOS_TX_REGION_CE);
            if ((c0 == 'U' && c1 == 'S') || (c0 == 'C' && c1 == 'A') || (c0 == 'P' && c1 == 'R'))
                CHECK(r == FPVOS_TX_REGION_FCC);
            else
                CHECK(r == FPVOS_TX_REGION_CE);
        }
    }

    uint32_t blk = 99u;
    int is_auto = 0;
    char cc[4];
    CHECK(fpvos_tx_parse_region("auto", &blk, &is_auto, cc) == 0 && is_auto == 1);
    CHECK(fpvos_tx_parse_region("fcc", &blk, NULL, NULL) == 0 && blk == FPVOS_TX_REGION_FCC);
    CHECK(fpvos_tx_parse_region("CE", &blk, NULL, NULL) == 0 && blk == FPVOS_TX_REGION_CE);
    CHECK(fpvos_tx_parse_region("14", &blk, NULL, NULL) == 0 && blk == 14u);
    CHECK(fpvos_tx_parse_region("15", &blk, NULL, NULL) != 0);
    CHECK(s2_detect_region_block(cc) == FPVOS_TX_REGION_CE);

    /* Staged region blocks: same request, different pwr.bin ceilings (FCC-high vs CE-low). */
    static uint8_t pwr_hi[8192], pwr_lo[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr_hi, rf, amt, 58); /* +29.0 dBm */
    make_synthetic_blobs(pwr_lo, rf, amt, 25); /* +12.5 dBm */
    struct fpvos_tx_temps t_ok;
    fpvos_tx_temps_eval(35, 35, 450, &t_ok);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sh, sl;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.ant_idx = 2u;
    q.pwr_mode = 2u;
    q.req_pwr_hdb = 48; /* +24.0 dBm ask */
    fpvos_tx_pwr_solve(&q, pwr_hi, rf, amt, 0x07u, 62, &t_ok, &sh);
    fpvos_tx_pwr_solve(&q, pwr_lo, rf, amt, 0x07u, 62, &t_ok, &sl);
    CHECK(sh.reject_mask == 0u && sh.eff_target_hdb == 48);
    CHECK(sl.reject_mask == 0u && sl.eff_target_hdb == 25);
    CHECK(sh.eff_target_hdb > sl.eff_target_hdb);
}

static void test_topology_and_frequency_gates(void) {
    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    struct fpvos_tx_temps t_ok;
    fpvos_tx_temps_eval(35, 35, 450, &t_ok);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.pwr_mode = 2u;
    q.req_pwr_hdb = 20;

    for (uint32_t ant = 0u; ant < 256u; ant++) {
        q.ant_idx = (uint8_t)ant;
        fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 25, &t_ok, &sol);
        if (ant <= 3u) {
            CHECK(sol.reject_mask == 0u);
            CHECK(sol.tx_lane == (uint8_t)(2u + (ant & 1u)));
        } else {
            CHECK((sol.reject_mask & FPVOS_TX_REJ_BAD_ANT) != 0u);
        }
    }

    static const uint32_t ok_freq[] = { 5470000u, 5600000u, 5724000u, 5725000u, 5845000u,
                                        5839000u, 5874000u, 5875000u, 5924000u };
    static const uint32_t bad_freq[] = { 5469000u, 5400000u, 5925000u, 6000000u, 2400000u };
    q.ant_idx = 2u;
    for (size_t i = 0u; i < sizeof ok_freq / sizeof ok_freq[0]; i++) {
        q.freq_khz = ok_freq[i];
        fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 25, &t_ok, &sol);
        if (ok_freq[i] == 5725000u || ok_freq[i] == 5845000u) /* pwr.bin 0x9c lockouts */
            CHECK((sol.reject_mask & FPVOS_TX_REJ_FORBIDDEN_CH) != 0u);
        else if (ok_freq[i] >= 5725000u && ok_freq[i] <= 5874000u)
            CHECK(sol.band == 4u && sol.reject_mask == 0u);
        else
            CHECK((sol.reject_mask & FPVOS_TX_REJ_BAD_FREQ) == 0u);
    }
    for (size_t i = 0u; i < sizeof bad_freq / sizeof bad_freq[0]; i++) {
        q.freq_khz = bad_freq[i];
        fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 25, &t_ok, &sol);
        CHECK((sol.reject_mask & FPVOS_TX_REJ_BAD_FREQ) != 0u);
    }
}

static void test_ceiling_below_the_table(void) {
    static uint8_t pwr[8192], rf[10240], amt[24576];
    struct fpvos_tx_temps t_ok, t_hot;
    fpvos_tx_temps_eval(35, 35, 450, &t_ok);
    fpvos_tx_temps_eval(81, 35, 600, &t_hot);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.ant_idx = 2u;
    q.pwr_mode = 2u;
    q.req_pwr_hdb = 40;
    for (int ceil = -20; ceil <= 30; ceil++) {
        make_synthetic_blobs(pwr, rf, amt, (int8_t)ceil);
        for (int mimo = 0; mimo < 2; mimo++) {
            for (int hot = 0; hot < 2; hot++) {
                const int limit = ceil - (mimo ? 6 : 0) - (hot ? 12 : 0);
                q.mimo_2tx = (uint8_t)mimo;
                fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 62, hot ? &t_hot : &t_ok, &sol);
                if (limit < FPVOS_TX_MIN_PWR_HDB)
                    CHECK(sol.reject_mask != 0u);
                else
                    CHECK(sol.reject_mask == 0u && sol.eff_target_hdb <= limit);
            }
        }
    }
}

static void test_power_clamp_grid(void) {
    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.ant_idx = 2u;
    q.pwr_mode = 2u;

    static const int32_t req_tab[] = { -40, -8, 0, 16, 20, 25, 48, 64, 99 };
    static const int32_t cap_tab[] = { -30, 0, 16, 25, 62, 80 };
    for (int mi = 0; mi < 2; mi++) {
        for (int th = 0; th < 2; th++) {
            struct fpvos_tx_temps t;
            fpvos_tx_temps_eval(th ? 81 : 35, 35, th ? 600 : 450, &t);
            uint8_t hot = 0u;
            hot = fpvos_tx_temps_hold(&t, hot);
            for (size_t ri = 0u; ri < sizeof req_tab / sizeof req_tab[0]; ri++) {
                for (size_t ci = 0u; ci < sizeof cap_tab / sizeof cap_tab[0]; ci++) {
                    for (uint32_t papr = 0u; papr <= 12u; papr += 6u) {
                        q.req_pwr_hdb = (int8_t)req_tab[ri];
                        q.mimo_2tx = (uint8_t)mi;
                        q.papr_backoff_hdb = (uint8_t)papr;
                        fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, cap_tab[ci], &t, &sol);
                        if (t.cutoff) {
                            CHECK((sol.reject_mask & FPVOS_TX_REJ_THERMAL_TRIP) != 0u);
                            continue;
                        }
                        CHECK(sol.reject_mask == 0u);
                        int32_t cap = oracle_eff_cap(sol.pwr_bin_cap_hdb, mi, th, cap_tab[ci]);
                        int32_t eff = req_tab[ri];
                        if (eff > cap) eff = cap;
                        if (eff < FPVOS_TX_MIN_PWR_HDB) eff = FPVOS_TX_MIN_PWR_HDB;
                        CHECK(sol.eff_target_hdb == (int8_t)eff);
                        CHECK(sol.eff_target_hdb <= sol.pwr_bin_cap_hdb + (mi ? -6 : 0) + (th ? -12 : 0));
                        CHECK(sol.gain_idx <= FPVOS_TX_GAIN_IDX_MAX);
                        CHECK(sol.txdfe_dig_gain == 0x80u || sol.txdfe_dig_gain == 0x40u || sol.txdfe_dig_gain == 0x20u);
                    }
                }
            }
        }
    }
}

static void test_gain_codes_and_spi_gates(void) {
    for (unsigned g = 0u; g <= 255u; g++) {
        int safe = ar8030_s2_tx_gain_is_safe((uint8_t)g);
        CHECK(safe == ((g <= AR8030_S2_TX_GAIN_SAFE_MAX) ? 1 : 0));
        ar8030_s2_rfc_tx_prog prog;
        int rc = ar8030_s2_build_rfc_tx_prog(0u, 1u, (uint8_t)g, 0x20u, 204800u, &prog);
        if (g > AR8030_S2_TX_GAIN_SAFE_MAX)
            CHECK(rc < 0);
        else if (g == 0u || g <= AR8030_S2_TX_GAIN_SAFE_MAX)
            CHECK(rc == 0);
    }

    ar8030_s2_rfc_tx_prog okp;
    CHECK(ar8030_s2_build_rfc_tx_prog(0u, 1u, 0x15u, 0x20u, AR8030_S2_MAX_TX_BURST_TICKS, &okp) == 0);
    CHECK(fpvos_sched_spi_safe(okp.spi_words, okp.spi_count));
    CHECK(fpvos_sched_spi_safe_ex(okp.spi_words, okp.spi_count, 0x15u));
    CHECK(!fpvos_sched_spi_safe_ex(okp.spi_words, okp.spi_count, (uint8_t)(AR8030_S2_TX_GAIN_SAFE_MAX - 1u)));

    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    struct fpvos_tx_temps t_ok;
    fpvos_tx_temps_eval(35, 35, 450, &t_ok);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.ant_idx = 2u;
    q.pwr_mode = 2u;
    for (int8_t req = -8; req <= 48; req += 4) {
        q.req_pwr_hdb = req;
        fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 62, &t_ok, &sol);
        CHECK(sol.reject_mask == 0u);
        uint32_t spi[64];
        memcpy(spi, okp.spi_words, okp.spi_count * 4u);
        CHECK(fpvos_sched_spi_patch_gain(spi, okp.spi_count, sol.rfic_tx_gain) >= 1u);
        if (sol.rfic_tx_gain <= FPVOS_SCHED_TX_GAIN_MAX)
            CHECK(fpvos_sched_spi_safe(spi, okp.spi_count));
        CHECK(fpvos_l1c_tx_safety_check_ex(spi, okp.spi_count, okp.desc_words, okp.desc_count,
                                           204800u, sol.rfic_tx_gain) == 1);
        if (sol.rfic_tx_gain > FPVOS_SCHED_TX_GAIN_MAX)
            CHECK(!fpvos_sched_spi_safe(spi, okp.spi_count));
    }
}

static void test_burst_duration_limits(void) {
    ar8030_s2_rfc_tx_prog prog;
    CHECK(ar8030_s2_build_rfc_tx_prog(0u, 1u, 0x10u, 0x20u, 1u, &prog) == 0);
    CHECK(ar8030_s2_build_rfc_tx_prog(0u, 1u, 0x10u, 0x20u, AR8030_S2_MAX_TX_BURST_TICKS, &prog) == 0);
    CHECK(ar8030_s2_build_rfc_tx_prog(0u, 1u, 0x10u, 0x20u, AR8030_S2_MAX_TX_BURST_TICKS + 1u, &prog) < 0);
    CHECK(ar8030_s2_build_rfc_tx_prog(0u, 1u, 0x10u, 0x20u, 0u, &prog) < 0);

    CHECK(ar8030_s2_build_rfc_tx_prog(0u, 1u, 0x15u, 0x20u, 204800u, &prog) == 0);
    CHECK(fpvos_l1c_tx_safety_check(prog.spi_words, prog.spi_count, prog.desc_count, 1u) == 1);
    CHECK(fpvos_l1c_tx_safety_check(prog.spi_words, prog.spi_count, prog.desc_count,
                                   FPVOS_L1C_MAX_BURST_TICKS) == 1);
    CHECK(fpvos_l1c_tx_safety_check(prog.spi_words, prog.spi_count, prog.desc_count, 0u) == 0);
    CHECK(fpvos_l1c_tx_safety_check(prog.spi_words, prog.spi_count, prog.desc_count,
                                   FPVOS_L1C_MAX_BURST_TICKS + 1u) == 0);

    uint32_t bt = ar8030_s2_txdfe_burst_ticks(10240u);
    CHECK(bt > 0u && bt <= FPVOS_L1C_MAX_BURST_TICKS);
    uint32_t over = ar8030_s2_txdfe_burst_ticks_at(10240u, 5600000.0);
    CHECK(over > FPVOS_L1C_MAX_BURST_TICKS);
}

static void test_duty_guard_exhaustive(void) {
    struct fpvos_tx_duty d;
    const uint32_t max_t = FPVOS_TX_DUTY_MAX_TICKS;

    fpvos_tx_duty_reset(&d);
    CHECK(fpvos_tx_duty_allow(&d, max_t, max_t) == 1);
    fpvos_tx_duty_record(&d, max_t);
    CHECK(fpvos_tx_duty_allow(&d, 1u, max_t) == 0);

    fpvos_tx_duty_reset(&d);
    fpvos_tx_duty_record(&d, max_t);
    for (uint32_t i = 0u; i < FPVOS_TX_DUTY_WIN_MS - 1u; i++) fpvos_tx_duty_tick(&d);
    CHECK(fpvos_tx_duty_allow(&d, 1u, max_t) == 0);
    fpvos_tx_duty_tick(&d);
    CHECK(fpvos_tx_duty_allow(&d, max_t, max_t) == 1);

    fpvos_tx_duty_reset(&d);
    uint32_t allowed = 0u, rejected = 0u;
    for (uint32_t ms = 0u; ms < 100u; ms++) {
        fpvos_tx_duty_tick(&d);
        if (fpvos_tx_duty_allow(&d, 122880u, max_t)) {
            fpvos_tx_duty_record(&d, 122880u);
            allowed++;
        } else {
            rejected++;
        }
    }
    CHECK(allowed == 50u && rejected == 50u);

    fpvos_tx_duty_reset(&d);
    CHECK(fpvos_tx_duty_allow(NULL, 1u, max_t) == 0);
}

static void test_calibration_and_blob_refusal(void) {
    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    struct fpvos_tx_temps t_ok;
    fpvos_tx_temps_eval(35, 35, 450, &t_ok);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.ant_idx = 2u;
    q.req_pwr_hdb = 20;

    for (uint32_t mask = 0u; mask < 8u; mask++) {
        fpvos_tx_pwr_solve(&q, pwr, rf, amt, mask, 25, &t_ok, &sol);
        if (mask == 0x07u)
            CHECK(sol.reject_mask == 0u);
        else
            CHECK((sol.reject_mask & FPVOS_TX_REJ_BLOBS_INVALID) != 0u);
    }

    amt[FPVOS_TX_AMT_FLAGS_OFF] = 0x00u;
    fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 25, &t_ok, &sol);
    CHECK((sol.reject_mask & FPVOS_TX_REJ_AMT_UNCAL) != 0u);
    amt[FPVOS_TX_AMT_FLAGS_OFF] = 0x80u;

    CHECK(fpvos_tx_pwr_validate_blobs(pwr, rf, amt, NULL) == 0x07u);
    amt[FPVOS_TX_AMT_FLAGS_OFF] = 0x00u;
    CHECK((fpvos_tx_pwr_validate_blobs(pwr, rf, amt, NULL) & 4u) == 0u);
    amt[FPVOS_TX_AMT_FLAGS_OFF] = 0x80u;
}

static void test_temperature_refusal(void) {
    static const struct {
        int16_t pa0, pa1, die;
        int expect_valid, expect_throttle, expect_cutoff;
    } k[] = {
        { 35, 35, 450, 1, 0, 0 },   { 0, 35, 450, 0, 0, 1 },    { 35, 0, 450, 0, 0, 1 },
        { 35, 35, 0, 0, 0, 1 },     { 79, 40, 600, 1, 0, 0 },   { 80, 40, 600, 1, 1, 0 },
        { 84, 40, 600, 1, 1, 0 },   { 85, 40, 600, 1, 1, 1 },   { 60, 85, 600, 1, 1, 1 },
        { 60, 60, 899, 1, 0, 0 },   { 60, 60, 900, 1, 1, 0 },   { 60, 60, 950, 1, 1, 1 },
        { -41, 35, 450, 0, 0, 1 },  { 35, 140, 450, 0, 1, 1 },
    };
    struct fpvos_tx_temps t;
    for (size_t i = 0u; i < sizeof k / sizeof k[0]; i++) {
        fpvos_tx_temps_eval(k[i].pa0, k[i].pa1, k[i].die, &t);
        CHECK((int)t.valid == k[i].expect_valid);
        CHECK((int)t.throttle == k[i].expect_throttle);
        CHECK((int)t.cutoff == k[i].expect_cutoff);
    }

    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5839000u;
    q.ant_idx = 2u;
    q.req_pwr_hdb = 20;

    struct fpvos_tx_temps t_cut;
    fpvos_tx_temps_eval(86, 40, 600, &t_cut);
    fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 25, &t_cut, &sol);
    CHECK((sol.reject_mask & FPVOS_TX_REJ_THERMAL_TRIP) != 0u);
    /* What is solved for a tripped state is throttled too: the DSP programs these gains while TX is off */
    CHECK(t_cut.throttle == 1u && sol.eff_target_hdb <= sol.pwr_bin_cap_hdb - 12);

    struct fpvos_tx_temps *null_t = NULL;
    fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 25, null_t, &sol);
    CHECK((sol.reject_mask & FPVOS_TX_REJ_THERMAL_TRIP) != 0u);
}

static void test_noop_programs_and_bad_antenna(void) {
    /* The bank-select no-op of join and tx-cal dry runs passes the scheduler's own safety check. */
    static const uint32_t k_noop_spi[2] = { 0x0780u, 0x7c00u };
    static const uint32_t k_join_noop_desc[7] = {
        0x383c0028u, 0x00000027u, 0x90000000u, 0x0000000au, 0x10000000u, 0x00000001u, 0x00000001u
    };
    CHECK(fpvos_sched_spi_safe(k_noop_spi, 2u));
    CHECK(fpvos_sched_desc_safe(k_join_noop_desc, 7u, AR8030_S2_MAX_TX_BURST_TICKS));

    static const uint32_t k_cal_noop_desc[11] = { 0x383c0028u, 0x00000027u, 1u, 1u, 1u, 1u, 0x90000000u,
                                                  0x0000000au, 0x10000000u, 0x00000001u, 0x00000001u };
    CHECK(fpvos_sched_spi_safe(k_noop_spi, 2u));
    CHECK(fpvos_sched_desc_safe(k_cal_noop_desc, 11u, AR8030_S2_MAX_TX_BURST_TICKS));

    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    struct fpvos_tx_temps t_ok;
    fpvos_tx_temps_eval(35, 35, 450, &t_ok);
    struct fpvos_tx_pwr_query q;
    struct fpvos_tx_pwr_solution sol;
    memset(&q, 0, sizeof q);
    q.freq_khz = 5800000u;
    q.pwr_mode = 2u;
    q.req_pwr_hdb = 40;
    for (uint32_t ant = 4u; ant < 32u; ant++) {
        q.ant_idx = (uint8_t)ant;
        fpvos_tx_pwr_solve(&q, pwr, rf, amt, 0x07u, 62, &t_ok, &sol);
        CHECK((sol.reject_mask & FPVOS_TX_REJ_BAD_ANT) != 0u);
        CHECK(sol.rfic_tx_gain == 0u);
    }
}

int main(void) {
    test_contract_constants();
    test_region_mapping_and_fallback();
    test_topology_and_frequency_gates();
    test_ceiling_below_the_table();
    test_power_clamp_grid();
    test_gain_codes_and_spi_gates();
    test_burst_duration_limits();
    test_duty_guard_exhaustive();
    test_calibration_and_blob_refusal();
    test_temperature_refusal();
    test_noop_programs_and_bad_antenna();
    if (g_fail) {
        fprintf(stderr, "fpvos_txlimits_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("fpvos_txlimits_test: OK\n");
    return 0;
}