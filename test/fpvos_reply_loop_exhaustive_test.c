/*
 * fpvos_reply_loop_exhaustive_test.c — every reply-loop order kind, resend, timing, malformed input.
 *
 * Rules are taken from include/fpvos_reply_loop.h, fpvos_rate.h, fpvos_link.h, fpvos_air_pwr.h.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_burst.h"
#include "fpvos_link.h"
#include "fpvos_rate.h"
#include "fpvos_reply_loop.h"

static const uint8_t k_ground[4] = { 1, 2, 3, 4 }, k_air[4] = { 0x11, 0x22, 0x33, 0x44 };

static void loop_zero(fpvos_reply_loop *l) {
    memset(l, 0, sizeof *l);
    fpvos_loop_reset(l);
}

static uint32_t take_order(fpvos_reply_loop *l, uint32_t head) {
    l->in[FPVOS_LOOP_WORDS] = fpvos_loop_check(head, l->in);
    return fpvos_loop_order(l, head);
}

static fpvos_link link_plain(void) {
    fpvos_link lk;
    fpvos_link_init(&lk, k_ground, 15u, 0, 0u);
    memcpy(lk.air, k_air, 4u);
    lk.have_air = 1;
    return lk;
}

static void feed_bits(fpvos_reply_loop *l, uint32_t kind) {
    fpvos_link base = link_plain();
    if (kind >= 8u) base.key_left = 1u;
    fpvos_link seq = base;
    uint32_t at0[FPVOS_LOOP_WORDS], atn[FPVOS_LOOP_WORDS];
    assert(fpvos_link_message(&base, 0u, -493312.5, 500.0f, at0) == 0);
    assert(fpvos_link_message(&seq, (uint8_t)(1u << (kind % 8u)), -493312.5, 500.0f, atn) == 0);
    for (uint32_t i = 0u; i < FPVOS_LOOP_WORDS; i++) l->in[i] = at0[i] ^ atn[i];
}

static void load_all_bit_patterns(fpvos_reply_loop *l, uint32_t *no) {
    for (uint32_t b = 0u; b < FPVOS_SAY_BITS; b++) {
        feed_bits(l, b);
        assert(take_order(l, FPVOS_SAY_HEAD(b, 0u, ++*no)) == 1u);
    }
}

static void load_always_message(fpvos_reply_loop *l, uint32_t *no) {
    fpvos_link base = link_plain();
    assert(fpvos_link_message(&base, 0u, -493312.5, 500.0f, l->in) == 0);
    assert(take_order(l, FPVOS_SAY_HEAD(FPVOS_SAY_ALWAYS, 0u, ++*no)) == 1u);
}

static void assert_next(fpvos_reply_loop *l, fpvos_link *k) {
    uint32_t want[FPVOS_LOOP_WORDS], got[FPVOS_LOOP_WORDS];
    const uint8_t n = (uint8_t)l->packet;
    assert(fpvos_link_message(k, n, -493312.5, 500.0f, want) == 0);
    fpvos_loop_next(l, got);
    assert(!memcmp(got, want, sizeof got));
}

static void test_order_sequence_and_checksum(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    uint32_t no = 0u;

    assert(take_order(&l, FPVOS_SAY_HEAD(0u, 0u, 0u)) == 0u && l.last == 0u);
    assert(take_order(&l, FPVOS_SAY_HEAD(0u, 0u, 2u)) == 0u && l.last == 0u);
    feed_bits(&l, 0u);
    assert(take_order(&l, FPVOS_SAY_HEAD(0u, 0u, 1u)) == 1u && l.last == 1u);

    const uint32_t head = FPVOS_SAY_HEAD(FPVOS_SAY_ALWAYS, 0u, 2u);
    memset(l.in, 0, sizeof l.in);
    l.in[FPVOS_LOOP_WORDS] = fpvos_loop_check(head, l.in);
    l.in[3] ^= 1u;
    assert(fpvos_loop_order(&l, head) == 0u && l.bad == 1u && l.last == 1u);
    l.in[3] ^= 1u;
    assert(take_order(&l, head) == 1u);

    l.last = 0xfffeu;
    feed_bits(&l, 1u);
    no = 0xffffu;
    assert(take_order(&l, FPVOS_SAY_HEAD(1u, 0u, no)) == 1u && l.last == no);
    feed_bits(&l, 2u);
    assert(take_order(&l, FPVOS_SAY_HEAD(2u, 0u, 0u)) == 1u && l.last == 0u);
}

static void test_times_queue_and_zero_count(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    fpvos_link k = link_plain();
    uint32_t no = 0u;
    load_all_bit_patterns(&l, &no);
    load_always_message(&l, &no);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_GO, 10u, ++no)) == 1u && l.on);

    const uint32_t h0 = FPVOS_SAY_HEAD(FPVOS_SAY_TIMES, 0u, ++no);
    assert(take_order(&l, h0) == 1u && l.head == l.tail);
    assert_next(&l, &k);

    fpvos_link r = k;
    r.mcs = 5;
    r.mcs_left = 100u;
    assert(fpvos_link_message(&r, 0u, -493312.5, 500.0f, l.in) == 0);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_TIMES, 2u, ++no)) == 1u);
    assert(l.head == l.tail + 1u);
    assert_next(&l, &r);
    assert_next(&l, &r);
    assert(l.tail == l.head);

    for (uint32_t i = 0u; i < FPVOS_LOOP_QUEUE; i++) {
        r.mcs = (int)(3 + i);
        r.mcs_left = 50u;
        assert(fpvos_link_message(&r, 0u, -493312.5, 500.0f, l.in) == 0);
        assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_TIMES, 1u, ++no)) == 1u);
    }
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_TIMES, 1u, no + 1u)) == 0u && l.last == no);
    memset(l.in, 0x44u, sizeof l.in);
    const uint32_t hq = l.head;
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_TIMES, 0u, no + 1u)) == 0u && l.head == hq);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_STOP, 0u, ++no)) == 1u && l.head == l.tail);
}

static void test_command_resend(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    fpvos_link rate = link_plain(), key, plain = link_plain();
    rate.mcs = 5;
    rate.mcs_left = 100u;
    key = rate;
    key.key_left = 100u;
    key.mcs = FPVOS_LINK_NO_MCS;
    key.mcs_left = 0u;
    uint32_t no = 0u;
    load_all_bit_patterns(&l, &no);
    load_always_message(&l, &no);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_GO, 50u, ++no)) == 1u);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_POLICY, FPVOS_POLICY(1, 1, 0, 1), ++no)) == 1u);

    assert(fpvos_link_message(&rate, 0u, -493312.5, 500.0f, l.in) == 0);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_TIMES, 3u, ++no)) == 1u);
    assert(fpvos_link_message(&key, 0u, -493312.5, 500.0f, l.in) == 0);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_COMMAND, 2u, ++no)) == 1u);

    for (uint32_t i = 0u; i < 9u; i++) { /* and when the queue is through, what is always said again */
        fpvos_link *who = i < 3u ? &rate : i < 5u ? &key : &plain;
        assert((l.tail == l.head) == (i >= 5u));
        assert_next(&l, who);
    }
    assert(l.tail == l.head);
}

static void test_stop_go_and_packet_wrap(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    fpvos_link k = link_plain();
    uint32_t no = 0u;
    load_all_bit_patterns(&l, &no);
    load_always_message(&l, &no);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_GO, 254u, ++no)) == 1u);

    for (uint32_t i = 0u; i < 6u; i++) assert_next(&l, &k);
    assert(l.packet == 4u);

    l.packet = 255u;
    assert_next(&l, &k);
    assert(l.packet == 0u);
}

static void test_rate_turn_timing(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    uint32_t no = 0u;
    fpvos_link k;
    fpvos_link_init(&k, k_ground, 15u, 0, 0u);
    memcpy(k.air, k_air, 4u);
    k.have_air = 1;

    for (uint32_t b = 0u; b < FPVOS_SAY_BITS; b++) {
        feed_bits(&l, b);
        assert(take_order(&l, FPVOS_SAY_HEAD(b, 0u, ++no)) == 1u);
    }
    fpvos_link x = k;
    uint32_t want[FPVOS_LOOP_WORDS];
    assert(fpvos_link_message(&x, 0u, -493312.5, 500.0f, want) == 0);
    memcpy(l.in, want, sizeof want);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_ALWAYS, 0u, ++no)) == 1u);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_GO, 0u, ++no)) == 1u);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_POLICY, FPVOS_POLICY(1, 1, 0, 1), ++no)) == 1u);

    const int rate = fpvos_rate_index(6);
    fpvos_link a = k, b;
    b = a;
    fpvos_link_ask_rate(&b, 6, 1u);
    assert(fpvos_link_message(&a, 1u, -493312.5, 500.0f, want) == 0);
    assert(fpvos_link_message(&b, 1u, -493312.5, 500.0f, l.in) == 0);
    for (uint32_t i = 0u; i < FPVOS_LOOP_WORDS; i++) l.in[i] ^= want[i];
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_RATE, FPVOS_SAY_RATE_AT((uint32_t)rate, 0u, 0u), ++no)) == 1u);
    b = a;
    fpvos_link_ask_rate(&b, 6, 0u);
    assert(fpvos_link_message(&b, 1u, -493312.5, 500.0f, l.in) == 0);
    for (uint32_t i = 0u; i < FPVOS_LOOP_WORDS; i++) l.in[i] ^= want[i];
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_RATE, FPVOS_SAY_RATE_AT((uint32_t)rate, 1u, 0u), ++no)) == 1u);

    fpvos_rate_go(&l.rate, rate, 0u);
    l.ask_left = FPVOS_RATE_RUN;
    for (uint32_t n = 0u; n < FPVOS_RATE_RUN; n++) {
        const uint32_t *turn = fpvos_loop_turn(&l, n, 0u);
        assert(turn == l.turn[0][rate]);
        assert(l.ask_left == FPVOS_RATE_RUN - 1u - n);
    }
    assert(!fpvos_loop_turn(&l, 0u, 0u));
    const uint32_t *name = fpvos_loop_turn(&l, 1u, 0u);
    assert(name == l.turn[1][rate]);

    l.policy &= ~(1u << 5);
    l.ask_left = FPVOS_RATE_RUN;
    assert(!fpvos_loop_turn(&l, 0u, 0u) && l.ask_left == 0u);
}

static void test_width_key_and_fall_times(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    fpvos_link kf = link_plain(), idle;
    kf.key_left = 100u;
    kf.key_no = 42u;
    idle = kf;
    idle.key_left = 0u;
    uint32_t no = 0u;
    load_all_bit_patterns(&l, &no);
    load_always_message(&l, &no);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_GO, 0u, ++no)) == 1u);

    /* codes there are none of: taken, so that the host does not say them for ever, and nothing is changed by them */
    static fpvos_reply_loop was;
    static const uint8_t k_none[] = { 0u, 1u, FPVOS_SAY_KEY + 1u, 99u, 255u };
    for (unsigned i = 0u; i < sizeof k_none; i++) {
        memset(l.in, 0x77, sizeof l.in);
        was = l;
        const uint32_t head = FPVOS_SAY_HEAD(FPVOS_SAY_WIDTH, k_none[i], ++no);
        assert(take_order(&l, head) == 1u);
        was.in[FPVOS_LOOP_WORDS] = l.in[FPVOS_LOOP_WORDS];
        was.last = no;
        assert(!memcmp(&l, &was, sizeof l));
    }
    fpvos_link wa = idle;
    fpvos_link_ask_width(&wa, 4u);
    assert(fpvos_link_message(&wa, 0u, -493312.5, 500.0f, l.in) == 0);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_WIDTH, 4u, ++no)) == 1u && (l.have_width & 4u));
    fpvos_loop_ask_width(&l, 20);
    assert(l.width_code == 4u && l.width_left == FPVOS_WIDTH_TIMES);

    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_POLICY, FPVOS_POLICY(0, 0, 0, 1), ++no)) == 1u);
    fpvos_loop_ask_key(&l);
    assert(!l.key_left && l.key_owed == 1u);
    assert(fpvos_link_message(&kf, 0u, -493312.5, 500.0f, l.in) == 0);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_WIDTH, FPVOS_SAY_KEY, ++no)) == 1u);
    assert(l.key_left == FPVOS_KEY_TIMES && !l.key_owed);
    fpvos_link w = idle;
    w.width = 4u;
    w.width_left = FPVOS_WIDTH_TIMES;
    for (uint32_t i = 0u; i < FPVOS_WIDTH_TIMES; i++) assert_next(&l, &w);
    kf.key_left = FPVOS_KEY_TIMES;
    for (uint32_t i = 0u; i < FPVOS_KEY_TIMES; i++) assert_next(&l, &kf);

    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_POLICY, FPVOS_POLICY(1, 1, FPVOS_RATES - 1, 1), ++no)) == 1u);
    const int target = fpvos_rate_index(8);
    fpvos_rate_go(&l.rate, target, 0u);
    const uint32_t dsp_rate = (uint32_t)k_fpvos_rate[target].stat + 1u;
    l.watched = dsp_rate;
    l.level = 8u * FPVOS_FALL_LIMIT * (FPVOS_FALL_ONE / 4u);
    l.level_n = 8u;
    const uint32_t falls0 = l.falls;
    fpvos_loop_half(&l, dsp_rate, 4u, 0u, 1u);
    assert(l.falls == falls0 + 1u && l.ask_left == FPVOS_FALL_TIMES);
}

/* One field wrong at a time, the rest as in a half burst that counts: nothing of the loop changes. */
static void test_heard_malformed(void) {
    static fpvos_reply_loop l, was;
    loop_zero(&l);
    static const struct { uint32_t rate, half, pairs, k, count; } bad[] = {
        { 0u, 0u, 4u, 5u, 11u }, { 99u, 0u, 4u, 5u, 11u }, { 4u, 2u, 4u, 5u, 40u }, { 4u, 0u, 0u, 5u, 11u },
        { 4u, 0u, FPVOS_WORDS_PAIRS + 1u, 5u, 11u }, { 4u, 0u, 4u, 0u, 14u },
    };
    uint32_t w[32] = { 0 };
    for (uint32_t p = 0u; p < 4u; p++) w[FPVOS_WORDS_TOOK + p] = 24u;
    was = l;
    for (unsigned i = 0u; i < sizeof bad / sizeof bad[0]; i++) {
        w[0] = bad[i].rate, w[1] = bad[i].half, w[2] = bad[i].pairs;
        fpvos_loop_heard(&l, w, bad[i].k, bad[i].count);
        assert(!memcmp(&l, &was, sizeof l));
    }
    w[0] = 4u, w[1] = 0u, w[2] = 4u;
    fpvos_loop_heard(&l, w, 5u, 11u);
    assert(l.blocks[3] == 1u && l.passes == was.passes + 96u);

    static const struct { uint32_t rate, pairs; } wide_bad[] = {
        { 0u, 4u }, { FPVOS_BURST_RATES + 1u, 4u }, { 1u, 0u }, { 1u, FPVOS_BURST_PAIRS + 1u },
    };
    uint32_t head[FPVOS_BURST_HEAD_WORDS] = { 0 };
    for (uint32_t p = 0u; p < 4u; p++) head[FPVOS_BURST_H_FAILS + p] = 2u << 12;
    was = l;
    for (unsigned i = 0u; i < sizeof wide_bad / sizeof wide_bad[0]; i++) {
        head[FPVOS_BURST_H_RATE] = wide_bad[i].rate, head[FPVOS_BURST_H_PAIRS] = wide_bad[i].pairs;
        fpvos_loop_heard_wide(&l, head);
        assert(!memcmp(&l, &was, sizeof l));
    }
    head[FPVOS_BURST_H_RATE] = 1u, head[FPVOS_BURST_H_PAIRS] = 4u;
    fpvos_loop_heard_wide(&l, head);
    assert(memcmp(&l, &was, sizeof l));
}

static void test_pwr_parts_and_policy_orders(void) {
    static fpvos_reply_loop l;
    loop_zero(&l);
    uint32_t no = 0u;

    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_AIR_MOST, 22u, ++no)) == 1u);
    assert(l.pwr.most == 22);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_AIR_FIXED, 17u, ++no)) == 1u);
    assert(l.pwr.fixed == 17);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_AIR_SAID, 80u, ++no)) == 1u);

    for (uint32_t part = 0u; part < FPVOS_SAY_PWR_PARTS; part++) {
        memset(l.in, (int)(0x40u + part), sizeof l.in);
        assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_RATE, FPVOS_SAY_PWR_AT(part, 0u), ++no)) == 1u);
    }
    assert(l.have_pwr[0] == (1u << FPVOS_SAY_PWR_PARTS) - 1u);

}

static void test_width_policy_timing(void) {
    static fpvos_reply_loop l;
    uint64_t now = 1000000u;
    uint32_t no = 0u, state = FPVOS_LOOP_SURE | FPVOS_LOOP_SEEKS;

    loop_zero(&l);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_POLICY, FPVOS_POLICY(1, 1, FPVOS_RATES - 1, 1), ++no)) == 1u);
    assert(take_order(&l, FPVOS_SAY_HEAD(FPVOS_SAY_WIDTHS, FPVOS_WIDTHS(1, 20, 0), ++no)) == 1u);
    l.width.steps = 2;
    l.width.step = 1;
    l.width.waits = 1;
    l.width.at[0] = 5;
    l.width.at[1] = 20;
    l.rate.on = 1;
    l.rate.target = 0;
    l.ask_left = 0;
    l.width_asked = now;
    now += FPVOS_RATE_ASK_US - 1u;
    fpvos_loop_policy(&l, now, 5u, state);
    assert(!l.width_left);
    now += 1u;
    fpvos_loop_policy(&l, now, 5u, state);
    assert(l.width_left == FPVOS_WIDTH_TIMES);
    assert(l.ask_left == FPVOS_RATE_RUN);
}

int main(void) {
    test_order_sequence_and_checksum();
    test_times_queue_and_zero_count();
    test_command_resend();
    test_stop_go_and_packet_wrap();
    test_rate_turn_timing();
    test_width_key_and_fall_times();
    test_heard_malformed();
    test_pwr_parts_and_policy_orders();
    test_width_policy_timing();
    puts("fpvos_reply_loop_exhaustive_test: ok");
    return 0;
}
