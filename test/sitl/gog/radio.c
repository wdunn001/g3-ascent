/*
 * radio.c: see gog.h. What of the Sparrow2 the bridge touches: memory at the chip's own addresses, the radio's timer, the L1C (its mailbox as
 * dsp/m7/l1c_fpvos.c answers it, the sample rings, the pre-lock gain, the scheduler of dsp/m7/l1c/txdfe.c with that file's checks and
 * the limits of include/fpvos_tx_pwr.h), and when the DSP begins and ends a job. The L1C's own code does not run here: the registers it drives are the
 * radio chip's. The per-carrier combiner on the CP core is not there either (as with FPVOS_NO_CP_MRC): the wideband combining is what is tried.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "gog.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "../chan.h"
#include "fpvos_burst.h"
#include "fpvos_l1c_lite.h"
#include "fpvos_rx_gain.h"
#include "fpvos_tx_pwr.h"
#include "fpvos_tx_sched.h"
#include "s2/s2_cm7.h"
#include "tg_fpvos_contract.h"
#include "usb.h"

#define W(a)  (*(volatile uint32_t *)(uintptr_t)(a))
#define MB    ((volatile struct fpvos_l1c_mbox *)(uintptr_t)TG_S2DSP_L1C_DTCM_GLOBAL)
#define TLM   ((volatile struct fpvos_l1c_tx_tlm *)(uintptr_t)(TG_S2DSP_L1C_DTCM_GLOBAL + 0x100u))
#define SC    ((struct fpvos_sched *)(uintptr_t)FPVOS_SCHED_BASE)
#define SHM   ((volatile uint32_t *)(uintptr_t)TG_S2DSP_L1C_CTRL_BASE)
#define DSP(o) W((uint32_t)TG_S2DSP_DSP_DMEM_AXI + (o))
#define CTL   ((uint32_t)TG_S2DSP_DSP_CTL_BASE)
#define RING  0x732f0000u
#define DUMP  0x50020000u
enum { FIQ1 = 0x31514946 };

/* From the antenna to the ring; and the block's last sample to the moment the bridge stamps it with (ap_fpvos.c, DOOR2_STAMP_TICKS: 13394 ticks) */
#define RX_LATE     (10 * SIM_US)
#define STAMP       115046u     /* the ms' tick at which the other DMA begins a new block: RING_STAMP_TICKS of the next less the same 13394 */
/* From the time the scheduler puts a reply to, to its first sample on the air. Not measured here: with this one number the constants that the mod has for
 * the reply's place (found on the air) put it where Open8030 listens, at every width. */
#define TX_LATE     (20 * SIM_US)
#define FULL        2000.0      /* the samples' size at -50 dBm and the most gain */

int gog_hot;
static gog_state g;
static int32_t g_loaded;

/* ---- memory ---- */

static void map(uint32_t from, uint32_t size) {
    if (mmap((void *)(uintptr_t)from, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) abort();
}
static void memory(void) { /* all of it anew, so all zero */
    map(0x40004000u, 0x2000u);                              /* clocks */
    map(0x48058000u, 0x2000u);
    map(0x50000000u, 0x30000u);                             /* resets, DUMP DMA */
    map(CTL & ~0xfffu, 0x1000u);
    map(0x52000000u, 0x120000u);                            /* the modem */
    map(0x61000000u, 0x180000u);                            /* the USB controller's and the others' shared memory */
    map(0x70200000u, 0x70000u);                             /* CP */
    map(0x71000000u, 0x50000u);
    map(0x71200000u, 0x90000u);                             /* L1C */
    map((uint32_t)TG_S2DSP_DSP_DMEM_AXI, 0x80000u);
    map(0x73000000u, 0x400000u);
    W(0x40004c20u) = W((uint32_t)TG_S2DSP_PMU_BASE + 0x20u) = 0x8524203fu; /* the DSP's PLL is locked */
}

/* ---- the clocks ---- */

static sim_t g_born, g_owed, g_latch_until;
static uint32_t g_first_tick;
static double tick_of(sim_t t) { return (double)(t - g_born) * 122.88e-6 + g_first_tick; } /* 122.88 MHz, counted on */
static uint32_t lin_of(sim_t t) { return (uint32_t)fmod(tick_of(t), (double)FPVOS_SCHED_WRAP); }
static uint32_t now_lin(void) { return lin_of(sim_now()); }
static void latch(void) { if (sim_now() >= g_latch_until) W(0x52000028u) = fpvos_sched_bb28(now_lin()); }

/* ---- the samples ---- */

static struct {
    int      on, door2, ants[2];
    double   fs;
    sim_t    at;                /* when sample 0 (of the count) is in the ring */
    uint32_t ring, wr0;         /* samples; what Door 2's counter had */
    uint64_t have;              /* samples written, from `at` on */
} rx;
static uint8_t g_step[4];
static double g_amp[4];
static uint32_t g_counter;

static uint32_t rate_ring(uint32_t rate) { return rate == FPVOS_L1C_RATE_15M36 ? 92160u : 89600u; }
static void gains(void) {
    for (int a = 0; a < 4; a++) {
        g_amp[a] = FULL * pow(10.0, (50.0 - 2.0 * g_step[a]) / 20.0);
        MB->gain_idx[a] = g_step[a], MB->gain_byte[a] = (uint8_t)(0x80 - g_step[a]);
    }
}
static int16_t cut(float v) { return (int16_t)(v > 2047.0f ? 2047 : v < -2048.0f ? -2048 : lrintf(v)); }

enum { PIECE = 2048 };
static double g_power[4], g_power_n;
static void fill(int all) {
    static ar8030_cf x[PIECE][4];
    if (!rx.on || sim_now() < rx.at) return;
    const uint64_t to = (uint64_t)((double)(sim_now() - rx.at) * 1e-12 * rx.fs) & ~15ull;
    if (to < rx.have + (all ? 1u : 512u)) return;
    const float noise = (float)(chan_noise(rx.fs) * 0.70710678);
    if (to > rx.have + rx.ring) rx.have = to - rx.ring;
    while (rx.have < to) {
        const int n = to - rx.have < PIECE ? (int)(to - rx.have) : PIECE;
        chan_take(rx.at + (sim_t)((double)rx.have / rx.fs * 1e12) - RX_LATE, rx.fs, g.khz * 1e3, n, x);
        for (int c = 0; c < (rx.door2 ? 4 : 2); c++) {
            const int a = rx.door2 ? c : rx.ants[c];
            const float amp = (float)g_amp[a];
            const uint32_t at = (uint32_t)(rx.have % rx.ring);
            ar8030_ci16 *const lane = (ar8030_ci16 *)(uintptr_t)(RING + (rx.door2 ? (uint32_t)c * TG_S2DSP_RXDFE_DOOR2_LANE_STRIDE : 4u * (uint32_t)c));
            const uint32_t each = rx.door2 ? 1u : 2u;
            float p = 0.0f;
            for (int k = 0; k < n; k++) {
                const uint32_t w = at + (uint32_t)k < rx.ring ? at + (uint32_t)k : at + (uint32_t)k - rx.ring;
                const float re = (x[k][a].re + noise * chan_gauss()) * amp, im = (x[k][a].im + noise * chan_gauss()) * amp;
                lane[w * each] = (ar8030_ci16){ cut(re), cut(im) };
                p += re * re + im * im;
            }
            g_power[a] += (double)(p > 1.0f ? p : 1.0f);
        }
        g_power_n += n;
        rx.have += (uint64_t)n;
    }
}
static void pointers(void) {
    if (!rx.on || sim_now() < rx.at) return;
    const uint64_t to = (uint64_t)((double)(sim_now() - rx.at) * 1e-12 * rx.fs) & ~15ull;
    if (rx.door2) W((uint32_t)TG_S2DSP_RXDFE_DOOR2_WR_CNT) = g_counter = rx.wr0 + (uint32_t)to;
    else W(DUMP + 0x5cu) = RING + (uint32_t)(to % rx.ring) * 8u;
}

static void capture(uint32_t rate, uint32_t mask, uint32_t want_door2, sim_t takes) {
    static const double k_fs[6] = { 15.36e6, 11.2e6, 22.4e6, 27.0e6, 17.0e6, 44.8e6 };
    rx.on = 1;
    rx.door2 = want_door2 && mask == 0xfu && (rate == FPVOS_L1C_RATE_11M2 || rate == FPVOS_L1C_RATE_22M4 || rate == FPVOS_L1C_RATE_44M8);
    rx.fs = k_fs[rate];
    rx.ring = rx.door2 ? TG_S2DSP_RXDFE_DOOR2_RING_WORDS : rate_ring(rate);
    rx.at = sim_now() + takes, rx.have = 0;
    for (int a = 0, n = 0; a < 4 && n < 2; a++) if (mask >> a & 1u) rx.ants[n++] = a, rx.ants[1] = a;
    W(DUMP + 0x38u) = 0u, W(DUMP + 0x5cu) = RING;
    if (rx.door2) rx.wr0 = g_counter;
    else { /* the blocks end with the timer's ms */
        const uint32_t past = (lin_of(rx.at) % FPVOS_SCHED_TICKS_SF + FPVOS_SCHED_TICKS_SF - STAMP) % FPVOS_SCHED_TICKS_SF;
        rx.at -= (sim_t)(past / 122.88e-6);
        rx.have = (uint64_t)((double)(sim_now() + takes - rx.at) * 1e-12 * rx.fs);
    }
    g_latch_until = sim_now() + takes;
    MB->rate_mode = rate, MB->ant_mask = mask;
    MB->ring_base = RING, MB->ring_len = rx.door2 ? rx.ring * 4u : rx.ring * 8u;
    MB->door2_en = (uint32_t)rx.door2;
    MB->door2_lane_stride = rx.door2 ? TG_S2DSP_RXDFE_DOOR2_LANE_STRIDE : 0u;
    MB->door2_ring_words = rx.door2 ? TG_S2DSP_RXDFE_DOOR2_RING_WORDS : 0u;
    MB->door2_wr0 = rx.door2 ? rx.wr0 : 0u;
    g.rate = (int)rate, g.door2 = rx.door2;
}

/* ---- the L1C ---- */

static struct { int on; uint32_t hold, quiet[4]; } g_agc;
static int32_t g_cap_hdb;
static int g_solved, g_eff_hdb;
static struct fpvos_tx_duty g_duty;
static struct { int on, first, spoke; uint32_t end, slot; sim_t air; int at; } g_tx;
static uint32_t g_ms, g_ms_tx, g_held_seq;
static sim_t g_ready;
static uint32_t g_status;
enum { GAIN_CODE = 0x10 };  /* what the solver would have found: below the highest that the scheduler's check allows */

static void agc(int on) { g_agc.on = on, g_agc.hold = 2u, memset(g_agc.quiet, 0, sizeof g_agc.quiet); }
static void agc_look(void) { /* l1c_fpvos.c: agc_on_8ms_tick() */
    if (!g_agc.on || g_tx.on) return;
    if (g_agc.hold) { g_agc.hold--; return; }
    for (int a = 0; a < 4; a++) {
        if (!(MB->ant_mask >> a & 1u)) continue;
        const uint32_t p = MB->rx_power[a];
        if (p > FPVOS_GAIN_CLIP) g_step[a] = (uint8_t)(g_step[a] + 4 > 43 ? 43 : g_step[a] + 4), g_agc.quiet[a] = 0;
        else if (p > FPVOS_GAIN_HIGH) { for (uint32_t q = p; q > FPVOS_GAIN_TARGET && g_step[a] < 43; q = q / 8u * 5u) g_step[a]++; g_agc.quiet[a] = 0; }
        else if (p < FPVOS_GAIN_LOW) { if (++g_agc.quiet[a] >= 4u) { g_agc.quiet[a] = 0; if (g_step[a]) g_step[a]--; } }
        else g_agc.quiet[a] = 0;
    }
    gains();
}

static void telemetry(void) {
    TLM->valid_mask = 7u;
    TLM->user_cap_hdb = g_cap_hdb;
    TLM->reject_mask = !g_solved ? (uint32_t)FPVOS_TX_REJ_NOT_SOLVED : gog_hot ? (uint32_t)FPVOS_TX_REJ_THERMAL_TRIP : 0u;
    TLM->solved_word0 = 30u | GAIN_CODE << 8 | 0x80u << 16;
    TLM->solved_word1 = 60u | (uint32_t)(uint8_t)g_eff_hdb << 8;
    TLM->solved_word2 = 25u << 8 | 2u << 16 | 0x14u << 24;
    const uint32_t c = gog_hot ? 95u : 45u;
    TLM->temps_word = c | c << 8 | (c * 10u) << 16;
    TLM->temp_flags = 1u | (gog_hot ? 6u : 0u);
    TLM->duty_ticks = g_duty.sum_ticks;
    TLM->magic = FPVOS_L1C_TX_TLM_MAGIC;
}

static void tx_off(void) { g_tx.on = 0; }

static uint32_t command(uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2, sim_t *takes) {
    *takes = 20 * SIM_US;
    switch (op) {
    case FPVOS_L1C_CMD_QUERY: return FPVOS_L1C_OK;
    case FPVOS_L1C_CMD_TUNE: {
        const uint32_t khz = a0 < 0x10000u ? (a0 + 3186u) * 1000u + 500u : a0, mask = a1 & 15u ? a1 & 15u : 3u, rate = a1 >> 8 & 15u;
        if (a0 < 0x10000u ? a0 < FPVOS_L1C_BAND4_NF_MIN || a0 > FPVOS_L1C_BAND4_NF_MAX : khz < FPVOS_L1C_BAND4_LO_MIN_KHZ || khz > FPVOS_L1C_BAND4_LO_MAX_KHZ) return FPVOS_L1C_BAD_ARG;
        if (rate > 5u) return FPVOS_L1C_BAD_ARG;
        const int automatic = (int32_t)a2 == FPVOS_L1C_GAIN_KEEP || a2 == FPVOS_L1C_GAIN_DB_MAX, keep = (int32_t)a2 == FPVOS_L1C_GAIN_KEEP && MB->center_khz;
        uint8_t was = 0;
        for (int a = 0; a < 4; a++) if ((MB->ant_mask >> a & 1u) && g_step[a] > was) was = g_step[a];
        for (int a = 0; a < 4; a++) g_step[a] = keep ? (MB->ant_mask >> a & 1u ? g_step[a] : was) : fpvos_l1c_gain_db_to_step(automatic ? 25 : (int32_t)a2, 0);
        const int again = MB->state == FPVOS_L1C_STATE_RUNNING && mask == MB->ant_mask && rate == MB->rate_mode;
        tx_off();
        *takes = again ? 300 * SIM_US : 3 * SIM_MS;
        fill(1);
        g.khz = khz;
        if (!again) capture(rate, mask, a1 & FPVOS_L1C_FLAG_DOOR2, *takes);
        MB->cur_nf = (rate >= FPVOS_L1C_RATE_22M4 ? 5u : 4u) << 16 | (khz / 1000u - 3186u);
        MB->center_khz = khz, MB->state = FPVOS_L1C_STATE_RUNNING;
        SHM[4] = 1u, SHM[30]++, SHM[31] = rate >= FPVOS_L1C_RATE_22M4 ? 0x504u : 0x404u, SHM[33]++;
        agc(automatic);
        gains();
        return FPVOS_L1C_OK;
    }
    case FPVOS_L1C_CMD_SET_RATE: {
        if (MB->state != FPVOS_L1C_STATE_RUNNING) return FPVOS_L1C_NOT_RUNNING;
        if (a0 > 5u) return FPVOS_L1C_BAD_ARG;
        const uint32_t mask = a1 & 15u ? a1 & 15u : MB->ant_mask;
        if (mask != MB->ant_mask) return command(FPVOS_L1C_CMD_TUNE, MB->center_khz, mask | a0 << 8 | (a1 & FPVOS_L1C_FLAG_DOOR2), (uint32_t)FPVOS_L1C_GAIN_KEEP, takes);
        *takes = 150 * SIM_US;
        capture(a0, mask, a1 & FPVOS_L1C_FLAG_DOOR2, *takes);
        if (g_agc.on) agc(1);
        return FPVOS_L1C_OK;
    }
    case FPVOS_L1C_CMD_SET_LPF: return MB->state == FPVOS_L1C_STATE_RUNNING ? FPVOS_L1C_OK : FPVOS_L1C_NOT_RUNNING;
    case FPVOS_L1C_CMD_SET_GAIN_STEPS: {
        if (MB->state != FPVOS_L1C_STATE_RUNNING) return FPVOS_L1C_NOT_RUNNING;
        agc(0);
        const uint32_t mask = a0 ? a0 & 15u : MB->ant_mask;
        fill(1);
        for (int a = 0; a < 4; a++) if (mask >> a & 1u) g_step[a] = (uint8_t)((a1 >> 8 * a & 255u) < 44u ? a1 >> 8 * a & 255u : 43u);
        gains();
        return FPVOS_L1C_OK;
    }
    case FPVOS_L1C_CMD_STOP:
        SC->enable = 0u, tx_off();
        rx.on = 0, MB->state = FPVOS_L1C_STATE_IDLE;
        return FPVOS_L1C_OK;
    case FPVOS_L1C_CMD_TX_PWR_INIT:
        g_cap_hdb = (int32_t)a1 > FPVOS_TX_MAX_CAP_HDB ? FPVOS_TX_MAX_CAP_HDB : (int32_t)a1;
        g_solved = 0;
        telemetry();
        return FPVOS_L1C_OK;
    case FPVOS_L1C_CMD_TX_PWR_SET: {
        const int want = (int8_t)(a1 >> 16);
        if (!a2) g_eff_hdb = want < g_cap_hdb ? want : g_cap_hdb, g_solved = 1, g.tx_dbm2 = (uint32_t)g_eff_hdb;
        telemetry();
        return FPVOS_L1C_OK;
    }
    case FPVOS_L1C_CMD_TX_CAL_SET: telemetry(); return FPVOS_L1C_OK;
    default: return FPVOS_L1C_BAD_CMD;
    }
}

static void skip(uint32_t tx, uint32_t frac) {
    fpvos_sched_advance(&tx, &frac, SC->period_q8);
    SC->next_tx = tx, SC->next_frac = frac;
}
static void refuse(const char *why) {
    SC->enable = 0u, MB->tx_rejects++;
    sim_log("l1c: no more replies: %s", why);
}
static void schedule(void) { /* txdfe.c: tx_poll_sched() */
    struct fpvos_sched *const s = SC;
    volatile uint32_t *const rfc = &W((uint32_t)TG_S2DSP_L1C_RFC_CMD_BASE);
    if (s->enable != FPVOS_SCHED_MAGIC || g_tx.on) return;
    if (s->anchor_gen != s->cur_gen) s->next_tx = s->anchor_tx, s->next_frac = s->anchor_frac, s->cur_gen = s->anchor_gen;
    const uint32_t lead = fpvos_l1c_sched_pipe_lead(s->lat_total), now = now_lin();
    uint32_t tx = s->next_tx, frac = s->next_frac, rem = 0u;
    for (int n = 0; n < 4; n++) {
        rem = fpvos_sched_sub(tx, now + lead);
        if (rem >= 3000u && rem < FPVOS_SCHED_WRAP / 2u) break;
        s->late++;
        fpvos_sched_advance(&tx, &frac, s->period_q8);
    }
    s->next_tx = tx, s->next_frac = frac;
    if (rem >= FPVOS_SCHED_WRAP / 2u || rem > 90000u) return;
    const uint32_t seq = s->consume_seq, k = seq & 1u;
    struct fpvos_sched_slot *const slot = &s->slot[k];
    if (slot->state != FPVOS_SLOT_READY || slot->seq != seq) {
        if (rem > 16000u) return;
        s->misses++;
        if (slot->state != FPVOS_SLOT_READY) s->miss_slot += slot->state == FPVOS_SLOT_PLAYING ? 0x10001u : 1u;
        else s->miss_seq++;
        skip(tx, frac);
        return;
    }
    uint32_t spi[64], desc[32];
    const uint32_t sn = rfc[2], dn = rfc[3], live = s->flags & FPVOS_SCHED_F_LIVE;
    if (sn < 2u || sn > 64u || dn < 5u || dn > 32u) { refuse("no program"); return; }
    for (uint32_t i = 0u; i < sn; i++) spi[i] = rfc[8u + i];
    fpvos_l1c_rfc_prepare_standalone(rfc + 72, dn, desc);
    if (live) {
        if (!g_solved) { refuse("no power"); return; }
        if (gog_hot) { skip(tx, frac); return; }
        if (!fpvos_tx_duty_allow(&g_duty, s->burst_ticks, FPVOS_TX_DUTY_MAX_TICKS)) { s->late++; skip(tx, frac); return; }
        if (!fpvos_sched_spi_patch_gain(spi, sn, GAIN_CODE) || !fpvos_l1c_tx_safety_check_ex(spi, sn, desc, dn, s->burst_ticks, GAIN_CODE)) { refuse("the program is not safe"); return; }
        fpvos_tx_duty_record(&g_duty, s->burst_ticks);
        g_tx.on = 1, g_tx.first = 1, g_tx.at = 0, g_tx.slot = k, g_ms_tx = 1u;
        g_tx.air = sim_now() + (sim_t)(fpvos_sched_sub(tx, now) / 122.88e-6) + TX_LATE;
        g_tx.end = (tx + s->burst_ticks + 6000u) % FPVOS_SCHED_WRAP;
        rfc[6] = 3u;
    }
    slot->state = live ? FPVOS_SLOT_PLAYING : FPVOS_SLOT_FREE;
    s->last_slot = k, s->last_wait = rem, s->last_bb28 = fpvos_sched_bb28(now);
    s->consume_seq = seq + 1u;
    s->fires++, MB->tx_fires++;
    if (!live) s->done++, MB->tx_done++;
    skip(tx, frac);
}
/* The samples go out as they are in the slot at that moment: the bridge writes them while the transmission runs */
static void transmit(void) {
    if (!g_tx.on) return;
    const struct fpvos_sched_slot *const slot = &SC->slot[g_tx.slot];
    const double t = (double)(sim_now() - g_tx.air + 25 * SIM_US) * 5.6e-6; /* the DMA fetches 25 us ahead */
    int to = t < 0.0 ? 0 : (int)t;
    if (to > (int)slot->nsamp) to = (int)slot->nsamp;
    if (g_tx.first ? to >= 1564 : to > g_tx.at) { /* (its size is taken from the first part) */
        chan_up(g_tx.first, g_tx.air, g.khz, g_eff_hdb / 2.0, (const ar8030_ci16 *)(uintptr_t)slot->addr + g_tx.at, to - g_tx.at);
        const ar8030_ci16 *const x = (const ar8030_ci16 *)(uintptr_t)slot->addr;
        if (g_tx.first) g.fires++, g_tx.spoke = 0;
        for (int i = g_tx.at; i < to && !g_tx.spoke; i++) if (x[i].i || x[i].q) g_tx.spoke = 1, g.spoke++;
        g_tx.first = 0, g_tx.at = to;
    }
    const uint32_t left = fpvos_sched_sub(g_tx.end, now_lin());
    if (left && left < FPVOS_SCHED_WRAP / 2u) return;
    g_tx.on = 0;
    W((uint32_t)TG_S2DSP_L1C_RFC_CMD_BASE + 24u) = 0u;
    if (SC->slot[g_tx.slot].state == FPVOS_SLOT_PLAYING) SC->slot[g_tx.slot].state = FPVOS_SLOT_FREE, SC->done++;
    MB->tx_done++;
}

static void each_ms(void) {
    SHM[5]++, SHM[6]++;
    fill(1);
    for (int a = 0; a < 4; a++) {
        MB->rx_power[a] = g_ms_tx || g_power_n < 1.0 ? 0u : (uint32_t)(g_power[a] / g_power_n);
        g_power[a] = 0.0;
    }
    g_power_n = 0.0;
    g_ms_tx = (uint32_t)g_tx.on;
    if ((g_ms & 7u) == 0u) agc_look();
    fpvos_tx_duty_tick(&g_duty);
    if (g_solved && g_ms % 100u == 0u) telemetry();
    if (SC->enable == FPVOS_SCHED_MAGIC) {
        if (SC->heartbeat != SC->hb_seen) SC->hb_seen = SC->heartbeat, SC->hb_age = 0u;
        else if (++SC->hb_age > FPVOS_SCHED_HB_MAX) SC->enable = 0u, SC->wd_trips++, MB->tx_wd_trips++, tx_off(), sim_log("l1c: the host is silent, no more replies");
    }
}

static void l1c(void *run) {
    if ((int32_t)(intptr_t)run != g_loaded || !g.up) return;
    MB->heartbeat++;
    latch();
    if (g_ready) { /* a command is under way */
        if (sim_now() >= g_ready) g_ready = 0, MB->rsp_status = g_status, MB->rsp_seq = g_held_seq;
    } else {
        const uint32_t ms = now_lin() / FPVOS_SCHED_TICKS_SF;
        transmit();
        if (MB->state == FPVOS_L1C_STATE_RUNNING) {
            if (ms != g_ms) g_ms = ms, each_ms();
            const uint32_t fast = SHM[36] == FIQ1;
            if (fast != (MB->rate_mode == FPVOS_L1C_RATE_11M2) && MB->rate_mode <= FPVOS_L1C_RATE_11M2) {
                capture(fast ? FPVOS_L1C_RATE_11M2 : FPVOS_L1C_RATE_15M36, MB->ant_mask, 0u, 150 * SIM_US);
                if (g_agc.on) agc(1);
            }
            schedule();
        }
        const uint32_t seq = MB->req_seq, op = MB->req_op;
        if (seq && seq != MB->rsp_seq && (!g_tx.on || op == FPVOS_L1C_CMD_STOP || op == FPVOS_L1C_CMD_QUERY)) {
            sim_t takes;
            g_status = command(op, MB->req_args[0], MB->req_args[1], MB->req_args[2], &takes);
            g_held_seq = seq, g_ready = sim_now() + takes;
        }
    }
    sim_at(sim_now() + 4 * SIM_US, l1c, run);
}

/* ---- the DSP ---- */

static struct { int boots, busy, wide; sim_t done; } g_dsp;
static void dsp(void) {
    if (W(CTL + 0xcu) == 0x20u) W(CTL + 0xcu) = 0u, g_dsp.boots = 1, g_dsp.busy = 0, g_dsp.wide = 0, g_dsp.done = sim_now() + SIM_MS, gog_dsp_reset(), DSP(0x100u) = 0u;
    if (g_dsp.boots == 1) {
        if (sim_now() < g_dsp.done) return;
        g_dsp.boots = 2, DSP(0x100u) = (uint32_t)TG_S2DSP_DSP_MAGIC;
    }
    if (g_dsp.boots != 2) return;
    const uint32_t op = DSP(0x104u);
    if (g_dsp.busy) {
        if (sim_now() < g_dsp.done) return;
        if (op == 9u) {
            g_dsp.wide ^= 1;
            gog_dsp_wide(g_dsp.wide);
            DSP(0x100u) = (uint32_t)TG_S2DSP_DSP_MAGIC ^ (g_dsp.wide ? FPVOS_BURST_MAGIC : 0u);
        }
        g_dsp.busy = 0, DSP(0x104u) = 0u;
        return;
    }
    if (!op) return;
    if (op == 9u) g_dsp.done = sim_now() + 500 * SIM_US;
    else {
        fill(1);
        g.jobs[(op & 7u) + (g_dsp.wide ? 8u : 0u)]++;
        g_dsp.done = sim_now() + gog_dsp_job(op, g_dsp.wide);
    }
    g_dsp.busy = 1;
}

/* ---- the bridge's processor ---- */

static void look(void) { latch(), fill(0), pointers(), dsp(); }
void gog_barrier(void) {
    if (g_owed) { const sim_t o = g_owed; g_owed = 0; sim_spend(o); }
    look();
}
uint32_t gog_cycles(void) {
    g_owed += 10 * SIM_NS;
    if (g_owed > 200 * SIM_NS) gog_barrier();
    return (uint32_t)(uint64_t)((double)(sim_now() + g_owed) * 416e-6);
}
void gog_turn(void) {
    g_owed += 300 * SIM_NS;
    gog_barrier();
}

int gog_bridge_main(void);
static void *bridge(void *unused) {
    (void)unused;
    gog_bridge_main();
    return NULL;
}
void gog_radio_start(void) {
    gog_radio_off();
    SIM_FRESH(gog_bridge);
    memory();
    memset(&g, 0, sizeof g), memset(&rx, 0, sizeof rx), memset(&g_dsp, 0, sizeof g_dsp), memset(&g_tx, 0, sizeof g_tx), memset(&g_duty, 0, sizeof g_duty), memset(&g_agc, 0, sizeof g_agc);
    g_solved = 0, g_ready = 0, g_owed = 0, g_latch_until = 0, g_ms = g_ms_tx = 0u, g_counter = sim_rand();
    g_born = sim_now(), g_first_tick = sim_rand() % FPVOS_SCHED_WRAP;
    MB->version = FPVOS_L1C_VERSION, MB->afe_locked = 1u, MB->rc_port[0] = MB->rc_port[1] = 16u;
    for (int a = 0; a < 4; a++) g_step[a] = 10;
    g_eff_hdb = 0, telemetry();
    MB->magic = FPVOS_L1C_MAGIC;
    g.up = 1;
    sim_at(sim_now(), l1c, (void *)(intptr_t)g_loaded);
    sim_spawn(SIM_GOGGLE_AP, "bridge", bridge, NULL);
}
void gog_radio_off(void) {
    g_loaded++, g.up = 0;
    usb_reset();
    sim_kill_side(SIM_GOGGLE_AP);
}
const gog_state *gog_look(void) {
    g.running = g.up && MB->state == FPVOS_L1C_STATE_RUNNING;
    for (int a = 0; a < 4 && g.up; a++) g.power[a] = MB->rx_power[a], g.step[a] = g_step[a];
    return &g;
}
