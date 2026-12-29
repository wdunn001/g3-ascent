/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * fpvos_tx_live.h: is somebody measuring the transmitter's temperatures right now? Without that there is no transmitting.
 *
 * DJI's AP program is what runs the radio's slow ADC. Ours stands in its place and does not. The temperatures in the shared memory
 * (0x61000540 ...) are then the last ones that DJI's program left there: plausible, below every limit, and they never change.
 * So the L1C no longer reads them. It takes temperatures only from struct fpvos_l1c_temps in its own memory, which it clears
 * when it starts, and only while they are live:
 *   1. each of the three sensors has its own count of finished conversions, and each count has gone up since the L1C began to look
 *      and within the last second. One sensor does not vouch for another;
 *   2. not all three values have stood still for a minute. One amplifier alone may: 49 C read again and again is a good reading.
 *      All three, the chip's tenths of a degree too, is a program that counts without measuring;
 *   3. the values are possible ones (fpvos_tx_temps_eval()).
 * Whether an input is wired to the sensor it is taken for cannot be seen here. That takes a comparison with DJI's readings on goggles.
 *
 * Nothing writes the struct yet, so the transmitter stays off. Whoever does writes, for each sensor: value, DSB, count; the count
 * only when the ADC says that a new conversion of that input is done, never from a loop that merely ran.
 */
#ifndef FPVOS_TX_LIVE_H
#define FPVOS_TX_LIVE_H

#include <stdint.h>

#include "fpvos_tx_pwr.h"

#define FPVOS_L1C_TEMPS_GLOBAL  0x712001c0u /* for the AP and the host; the L1C's own 0x200001c0 */
#define FPVOS_L1C_TEMPS_MAGIC   0x31504d54u /* 'TMP1' */

#define FPVOS_TX_LIVE_OLD_MS    1000u   /* a sensor without a new conversion for so long is not measured */
#define FPVOS_TX_LIVE_STILL_MS  60000u  /* all values the same for so long: not measured either */

struct fpvos_l1c_temps {
    uint32_t magic;
    uint32_t count[3];  /* finished conversions: amplifier 0, amplifier 1, chip */
    int32_t  value[3];  /* deg C, deg C, 0.1 deg C */
    uint32_t spare[9];
};
_Static_assert(sizeof(struct fpvos_l1c_temps) == 64u, "l1c_temps size");

/* The L1C's side. All zero: nothing seen yet */
struct fpvos_tx_live {
    uint32_t looked;
    uint32_t count[3];
    int32_t  value[3];
    uint32_t age_ms[3];
    uint32_t still_ms;
};

static inline void fpvos_tx_live_forget(struct fpvos_tx_live *l) {
    l->looked = 0u;
    l->still_ms = FPVOS_TX_LIVE_STILL_MS;
    for (uint32_t i = 0u; i < 3u; i++) l->age_ms[i] = FPVOS_TX_LIVE_OLD_MS;
}

static inline uint32_t fpvos_tx_live_add(uint32_t was, uint32_t ms, uint32_t most) {
    return was >= most || ms >= most - was ? most : was + ms;
}

/* `ms` have gone by */
static inline void fpvos_tx_live_pass(struct fpvos_tx_live *l, uint32_t ms) {
    for (uint32_t i = 0u; i < 3u; i++) l->age_ms[i] = fpvos_tx_live_add(l->age_ms[i], ms, FPVOS_TX_LIVE_OLD_MS);
    l->still_ms = fpvos_tx_live_add(l->still_ms, ms, FPVOS_TX_LIVE_STILL_MS);
}

/* A look. Not live: `out` is what three zeros give, invalid and cut off. */
static inline void fpvos_tx_live_look(struct fpvos_tx_live *l, const volatile struct fpvos_l1c_temps *m, struct fpvos_tx_temps *out) {
    int live = 1;
    int32_t v[3];
    fpvos_tx_temps_eval(0, 0, 0, out);
    if (m->magic != FPVOS_L1C_TEMPS_MAGIC) {
        fpvos_tx_live_forget(l);
        return;
    }
    if (!l->looked) fpvos_tx_live_forget(l);
    for (uint32_t i = 0u; i < 3u; i++) {
        const uint32_t n = m->count[i];
        v[i] = m->value[i];
        if (!l->looked || (int32_t)(n - l->count[i]) < 0) { /* the first look, or its writer began anew: nothing to compare with yet */
            l->age_ms[i] = FPVOS_TX_LIVE_OLD_MS;
        } else if (n != l->count[i]) {
            l->age_ms[i] = 0u;
            if (v[i] != l->value[i]) l->still_ms = 0u;
        }
        l->count[i] = n;
        l->value[i] = v[i];
        if (l->age_ms[i] >= FPVOS_TX_LIVE_OLD_MS || v[i] < -32768 || v[i] > 32767) live = 0;
    }
    l->looked = 1u;
    if (live && l->still_ms < FPVOS_TX_LIVE_STILL_MS) fpvos_tx_temps_eval((int16_t)v[0], (int16_t)v[1], (int16_t)v[2], out);
}

/* Where DJI's programs keep theirs, amplifier 0, amplifier 1 and chip: two places, for two versions of scp.img. For `tx-safe temps` only */
static const uint32_t k_fpvos_stock_temps[2][3] = {
    { FPVOS_TX_SCP_TEMP_PA0, FPVOS_TX_SCP_TEMP_PA1, FPVOS_TX_SCP_TEMP_DIE },
    { 0x6100053cu, 0x61000540u, 0x610006d4u },
};
static inline int fpvos_stock_temps_at(uint32_t addr) {
    for (uint32_t i = 0u; i < 6u; i++) if (k_fpvos_stock_temps[i / 3u][i % 3u] == addr) return 1;
    return 0;
}

/* What `tx-safe temps` found: 0 no temperatures there to begin with, 1 cleared and nobody wrote them again, 2 somebody did */
static inline int fpvos_stock_temps_verdict(int found, int written) { return !found ? 0 : written ? 2 : 1; }

#endif
