/*
 * fpvos_l1c_temps_test.c: the L1C program, run on the host with plain memory where its registers are. Does it transmit without
 * somebody measuring the temperatures? What DJI's program left in the shared memory must not count, a program that measures must,
 * and when its readings stop the transmitter has to go off.
 *
 * Plain memory does not behave like the chip. This shows what the program decides and writes, not what the silicon does.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

/* stand-ins for s2_cm7.h and s2_crt0.h, which are ARM */
#define FPVOS_S2_CM7_H
#define S2_CM7_H
#define FPVOS_S2_CRT0_H
#define S2_CRT0_H
#define S2_REG32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define S2_REG16(addr) (*(volatile uint16_t *)(uintptr_t)(addr))
#define S2_REG8(addr)  (*(volatile uint8_t  *)(uintptr_t)(addr))
#define CM7_SCB_CFSR   0xe000ed28u
#define CM7_SCB_HFSR   0xe000ed2cu
static inline void cm7_dsb(void) {}
static inline void cm7_isb(void) {}
static inline void cm7_dmb(void) {}
static inline void cm7_nop(void) {}
static inline void cm7_wfi(void) {}

#define main l1c_main
#include "../dsp/m7/l1c_fpvos.c"
#undef main
#include "fpvos_tx_blobs.h"

static int g_fail;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                                             \
        }                                                                         \
    } while (0)

#define TIMER 0x52000028u
#define FIRED (MDM_SEQ0_CTRL + 0x10u)
#define CMD   ((struct l1c_rfc_cmd_shm *)(uintptr_t)L1C_RFC_CMD_ADDR)
#define SCHED ((struct fpvos_sched *)(uintptr_t)FPVOS_SCHED_BASE)

static int map(uint32_t at, size_t len) {
    void *p = mmap((void *)(uintptr_t)at, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    return p == (void *)(uintptr_t)at;
}

/* ---- a program that measures ---- */
static struct { int on[3]; int32_t v[3]; int wander; uint32_t n; } g_adc;
static void adc(void) {
    if (!g_adc.on[0] && !g_adc.on[1] && !g_adc.on[2]) return;
    g_adc.n++;
    for (int i = 0; i < 3; i++) {
        if (!g_adc.on[i]) continue;
        g_temps.value[i] = g_adc.v[i] + (i == 2 && g_adc.wander ? (int32_t)(g_adc.n / 3u % 4u) : 0);
        g_temps.count[i]++;
    }
    g_temps.magic = FPVOS_L1C_TEMPS_MAGIC;
}
static void adc_all(int32_t pa0, int32_t pa1, int32_t die, int wander) {
    g_adc.on[0] = g_adc.on[1] = g_adc.on[2] = 1;
    g_adc.v[0] = pa0, g_adc.v[1] = pa1, g_adc.v[2] = die, g_adc.wander = wander;
}

static uint32_t g_sf;
/* the main loop's ms, with a heartbeat from the host; measured 20 times a second */
static void run(uint32_t ms) {
    while (ms--) {
        if (g_sf % 50u == 0u) adc();
        g_sf++;
        S2_REG32(TIMER) = (g_sf & 0x3ffu) << 20;
        SCHED->heartbeat++;
        tx_on_1khz_tick(&g_mbox, &g_tx_tlm);
    }
}

static const uint32_t k_spi[14] = { 0x0780u, 0x7c00u, 0x1710u, 0x160fu, 0x1007u, 0x166bu, 0x0780u, 0x7c00u, 0x1000u, 0x160fu, 0x3800u, 0x3e0fu, 0x0780u, 0x7c00u };
/* amplifier on, TXDFE on, a wait, TXDFE off, amplifier off */
static const uint32_t k_desc[15] = { 0x383c0028u, 0x27u, 1u, 1u, 1u, 1u, 0x29140001u, 0x30110a8cu, 0xffffu, 0x301001eau, 0x29000229u, 0x29080001u, 0xau, 0x10000000u, 1u };
static const uint32_t k_quiet_spi[2] = { 0x0780u, 0x7c00u };
static const uint32_t k_quiet_desc[7] = { 0x383c0028u, 0x27u, 0x90000000u, 0xau, 0x10000000u, 1u, 1u };

/* one program at once. 1: it was played */
static int shot(const uint32_t *spi, uint32_t sc, const uint32_t *desc, uint32_t dc, int samples) {
    struct l1c_rfc_cmd_shm *c = CMD;
    g_tx_active = 0u;
    fpvos_tx_duty_reset(&g_tx_duty);
    for (uint32_t i = 0; i < sc; i++) c->spi_words[i] = spi[i];
    for (uint32_t i = 0; i < dc; i++) c->desc_words[i] = desc[i];
    c->spi_cnt = sc, c->desc_cnt = dc, c->target_sf = 0u, c->status = 0u;
    c->txdfe_en = samples ? 1u : 0u;
    S2_REG32(L1C_TXDFE_DESC_ADDR + 4u) = 10u << 14;
    S2_REG32(FIRED) = 0u;
    c->arm_magic = L1C_RFC_ARM_MAGIC;
    tx_poll_oneshot(&g_mbox);
    CHECK(c->arm_magic == 0u);
    const int played = S2_REG32(FIRED) == 1u;
    CHECK(played == (c->status == 1u));
    return played;
}
static int burst(void) { return shot(k_spi, 14u, k_desc, 15u, 1); }

/* one slot of the scheduler, due now. 1: it was played */
static int reply(uint32_t flags, const uint32_t *spi, uint32_t sc, const uint32_t *desc, uint32_t dc) {
    struct fpvos_sched *s = SCHED;
    g_tx_active = 0u;
    fpvos_tx_duty_reset(&g_tx_duty);
    for (uint32_t i = 0; i < sc; i++) CMD->spi_words[i] = spi[i];
    for (uint32_t i = 0; i < dc; i++) CMD->desc_words[i] = desc[i];
    CMD->spi_cnt = sc, CMD->desc_cnt = dc, CMD->arm_magic = 0u;
    s->flags = flags, s->burst_ticks = 100000u, s->lat_total = 0u, s->period_q8 = 691200u << 8;
    s->anchor_gen = s->cur_gen;
    s->next_tx = fpvos_sched_lin(S2_REG32(TIMER)) + 20000u, s->next_frac = 0u;
    s->slot[s->consume_seq & 1u].seq = s->consume_seq;
    s->slot[s->consume_seq & 1u].state = FPVOS_SLOT_READY;
    s->enable = FPVOS_SCHED_MAGIC;
    S2_REG32(FIRED) = 0u;
    tx_poll_sched(&g_mbox);
    return S2_REG32(FIRED) == 1u;
}
static int live_reply(void) { return reply(FPVOS_SCHED_F_LIVE | FPVOS_SCHED_F_WAIT, k_spi, 14u, k_desc, 15u); }

static uint32_t power(void) { /* CMD_TX_PWR's init and set: channel, antenna 0, +10 dBm */
    CHECK(dispatch_cmd(FPVOS_L1C_CMD_TX_PWR_INIT, FPVOS_TX_REGION_CE, 25u, 0u) == FPVOS_L1C_OK);
    return dispatch_cmd(FPVOS_L1C_CMD_TX_PWR_SET, 5800000u, 2u << 4 | 20u << 16, 0u);
}

static void start(void) { /* as after a load */
    memset(&g_adc, 0, sizeof g_adc);
    memset(&g_tx_live, 0, sizeof g_tx_live);
    memset(&g_tx_temps, 0, sizeof g_tx_temps);
    memset(&g_tx_sol, 0, sizeof g_tx_sol);
    g_tx_pwr_solved = g_tx_blobs_mask = 0u;
    g_tx_hot = g_tx_held = 0u;
    clear_mbox();
    g_mbox.state = FPVOS_L1C_STATE_RUNNING;
    /* what DJI's program left, at both places: fine values, and they do not change */
    static const uint32_t at[2][3] = { { 0x61000540u, 0x61000544u, 0x61000714u }, { 0x6100053cu, 0x61000540u, 0x610006d4u } };
    for (int s = 0; s < 2; s++) S2_REG32(at[s][0]) = 54u, S2_REG32(at[s][1]) = 52u, S2_REG32(at[s][2]) = 536u;
}

/* What is left over does not open the transmitter, however long one waits and whichever way it is asked to */
static void test_leftovers(void) {
    start();
    CHECK(power() == FPVOS_L1C_TX_REJECTED);
    for (int k = 0; k < 5; k++) {
        run(500);
        CHECK(!burst());
        CHECK(!live_reply());
        CHECK(!shot(k_spi, 14u, k_desc, 15u, 0)); /* without samples: the amplifier would be on all the same */
    }
    CHECK(dispatch_cmd(FPVOS_L1C_CMD_TX_LOOPBACK, 2u | 0x46u << 8, 5839000u, 0u) == FPVOS_L1C_TX_REJECTED);
    CHECK(g_mbox.state == FPVOS_L1C_STATE_RUNNING);
    CHECK(dispatch_cmd(FPVOS_L1C_CMD_TX_LOOPBACK, 2u | 1u << 17, 0u, 0u) == FPVOS_L1C_OK); /* off is always possible */
    g_mbox.state = FPVOS_L1C_STATE_RUNNING;
    CHECK(S2_REG32(RF_GPIO_BANK1) == 0u);
    CHECK((g_tx_tlm.temp_flags & 5u) == 4u);      /* not live, cut off */
    CHECK(g_tx_tlm.reject_mask & FPVOS_TX_REJ_THERMAL_TRIP);
    for (int32_t v = -200; v <= 200; v += 7) {     /* whatever they are, and also when they move */
        S2_REG32(0x61000540u) = S2_REG32(0x61000544u) = (uint32_t)v, S2_REG32(0x61000714u) = (uint32_t)(v * 10);
        run(100);
        CHECK(!burst());
    }
}

static void test_live(void) {
    start();
    (void)power();
    adc_all(49, 51, 498, 1);
    run(300);
    CHECK((g_tx_tlm.temp_flags & 7u) == 1u && (int8_t)g_tx_tlm.temps_word == 49);
    CHECK(burst() && live_reply());
    CHECK(shot(k_spi, 14u, k_desc, 15u, 0));
    /* readings stop: off within a second and a bit, on the scheduler's side too, and not before */
    g_adc.on[0] = g_adc.on[1] = g_adc.on[2] = 0;
    run(500);
    CHECK(live_reply());
    S2_REG32(RF_GPIO_BANK1) = 0x14u; /* as if it had been left on */
    run(650);
    CHECK(S2_REG32(RF_GPIO_BANK1) == 0u);
    CHECK(!burst() && !live_reply() && !shot(k_spi, 14u, k_desc, 15u, 0));
    CHECK(SCHED->enable == FPVOS_SCHED_MAGIC); /* the rhythm goes on */
    adc_all(49, 51, 498, 1);
    run(300);
    CHECK(burst() && live_reply());
    /* any one of the three alone is enough to stop it */
    for (int i = 0; i < 3; i++) {
        adc_all(49, 51, 498, 1);
        run(300);
        CHECK(live_reply());
        g_adc.on[i] = 0;
        run(1200);
        CHECK(!live_reply() && !burst());
    }
    /* hot, and impossible */
    static const struct { int32_t v[3]; int may; } k[] = {
        { { 49, 51, 498 }, 1 }, { { 85, 51, 498 }, 0 }, { { 82, 51, 498 }, 0 }, { { 79, 51, 498 }, 1 }, { { 81, 51, 498 }, 1 }, { { 49, 85, 498 }, 0 },
        { { 49, 51, 498 }, 1 }, { { 49, 51, 950 }, 0 }, { { 49, 51, 498 }, 1 }, { { 0, 51, 498 }, 0 }, { { 49, -99, 498 }, 0 }, { { 49, 51, 65536 + 498 }, 0 },
        { { 65536 + 49, 51, 498 }, 0 }, { { 49, 51, 498 }, 1 },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        adc_all(k[i].v[0], k[i].v[1], k[i].v[2], 1);
        run(300);
        CHECK(live_reply() == k[i].may);
        CHECK(burst() == k[i].may);
    }
    /* its memory is cleared, or a writer begins anew */
    memset((void *)(uintptr_t)&g_temps, 0, sizeof g_temps);
    g_adc.on[0] = g_adc.on[1] = g_adc.on[2] = 0;
    run(101);
    CHECK(!live_reply() && !burst());
}

static void test_loopback_live(void) {
    start();
    (void)power();
    adc_all(49, 51, 498, 1);
    run(300);
    CHECK(dispatch_cmd(FPVOS_L1C_CMD_TX_LOOPBACK, 2u | 0x46u << 8, 5839000u, 0u) != FPVOS_L1C_TX_REJECTED);
    CHECK((S2_REG32(RF_GPIO_BANK1) & 0x34u) == 0u);
    (void)dispatch_cmd(FPVOS_L1C_CMD_TX_LOOPBACK, 2u | 1u << 17, 0u, 0u);
}

/* Counts that go up without the values ever moving: a loop, not a sensor. Amplifiers alone may stand still. */
static void test_still(void) {
    start();
    (void)power();
    adc_all(49, 51, 498, 1);
    run(130000);
    CHECK(live_reply());
    adc_all(49, 51, 498, 0);
    run(59000);
    CHECK(live_reply());
    run(1500);
    CHECK(!live_reply() && !burst());
    adc_all(49, 51, 498, 1);
    run(300);
    CHECK(live_reply());
}

/* One reading that was there before the first look is no reading: it may be old */
static void test_first_look(void) {
    start();
    adc_all(49, 51, 498, 0);
    for (int i = 0; i < 9; i++) adc();
    g_adc.on[0] = g_adc.on[1] = g_adc.on[2] = 0;
    (void)power();
    run(300);
    CHECK(!burst() && !live_reply());
    CHECK(power() == FPVOS_L1C_TX_REJECTED);
}

/* Late ticks count for the time they took */
static void test_late_ticks(void) {
    start();
    (void)power();
    adc_all(49, 51, 498, 1);
    run(300);
    g_adc.on[0] = g_adc.on[1] = g_adc.on[2] = 0;
    CHECK(live_reply());
    for (int i = 0; i < 100; i++) { g_sf += 14u; run(1); }
    CHECK(!live_reply());
}

static void test_quiet(void) {
    start();
    (void)power();
    /* a dry run stays possible, a program that only calls itself one does not */
    CHECK(shot(k_quiet_spi, 2u, k_quiet_desc, 7u, 0));
    CHECK(reply(0u, k_quiet_spi, 2u, k_quiet_desc, 7u));
    CHECK(!reply(0u, k_spi, 14u, k_desc, 15u));
    CHECK(SCHED->enable == 0u);
    static const uint32_t no_pins[8] = { 0x383c0028u, 0x27u, 1u, 1u, 1u, 1u, 0x10000000u, 1u }; /* the RFIC's transmitter alone */
    CHECK(!shot(k_spi, 14u, no_pins, 8u, 0));
    static const uint32_t pins[9] = { 0x383c0028u, 0x27u, 1u, 1u, 1u, 1u, 0x29140001u, 0x10000000u, 1u };
    CHECK(!shot(k_quiet_spi, 2u, pins, 9u, 0));
    /* with live readings: an amplifier without samples is held to the longest burst */
    adc_all(49, 51, 498, 1);
    run(300);
    static const uint32_t is_long[15] = { 0x383c0028u, 0x27u, 1u, 1u, 1u, 1u, 0x29140001u, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0x29000229u, 0xau, 0x10000000u, 1u };
    CHECK(!shot(k_spi, 14u, is_long, 15u, 0));
    CHECK(shot(k_spi, 14u, k_desc, 15u, 0));
}

static void test_stock_places(void) {
    CHECK(fpvos_stock_temps_at(0x61000540u) && fpvos_stock_temps_at(0x6100053cu) && fpvos_stock_temps_at(0x610006d4u));
    CHECK(fpvos_stock_temps_at(0x61000544u) && fpvos_stock_temps_at(0x61000714u));
    CHECK(!fpvos_stock_temps_at(0x61000538u) && !fpvos_stock_temps_at(0x61000548u) && !fpvos_stock_temps_at(0u));
    CHECK(fpvos_stock_temps_verdict(0, 0) == 0 && fpvos_stock_temps_verdict(1, 0) == 1 && fpvos_stock_temps_verdict(1, 1) == 2);
}

int main(void) {
    const int ok = map(0x40000000u, 0x100000u) && map(0x48050000u, 0x20000u) && map(0x50000000u, 0x100000u) && map(0x52000000u, 0x200000u) &&
                   map(0x61000000u, 0x2000u) && map(0x73000000u, 0x400000u) && map(0xe000e000u, 0x1000u);
    if (!ok) {
        fprintf(stderr, "fpvos_l1c_temps_test: no memory at the registers' addresses\n");
        return 1;
    }
    for (uint32_t port = 0; port < 2u; port++) S2_REG32(0x52008800u + port * 0x800u + 0x44u) = 6u; /* SPI transfers end */
    S2_REG32(AFE_LOCK_REG) = 1u;
    static uint8_t pwr[8192], rf[10240], amt[24576];
    make_synthetic_blobs(pwr, rf, amt, 25);
    memcpy((void *)(uintptr_t)FPVOS_TX_PWR_TABLE_ADDR, pwr, sizeof pwr);
    memcpy((void *)(uintptr_t)FPVOS_TX_RF_NVRAM_ADDR, rf, sizeof rf);
    memcpy((void *)(uintptr_t)FPVOS_TX_AMT_TABLE_ADDR, amt, sizeof amt);

    test_leftovers();
    test_live();
    test_loopback_live();
    test_still();
    test_first_look();
    test_late_ticks();
    test_quiet();
    test_stock_places();
    if (g_fail) {
        fprintf(stderr, "fpvos_l1c_temps_test: %d checks FAILED\n", g_fail);
        return 1;
    }
    printf("fpvos_l1c_temps_test: OK\n");
    return 0;
}
