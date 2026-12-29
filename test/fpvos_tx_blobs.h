/* Made-up calibration tables (pwr.bin, rf_nvram.bin, amt.bin) that pass fpvos_tx_pwr_validate_blobs().
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef FPVOS_TX_BLOBS_H
#define FPVOS_TX_BLOBS_H

#include <stdint.h>
#include <string.h>

#include "fpvos_tx_pwr.h"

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

#endif
