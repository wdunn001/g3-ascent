/*
 * rec_fuzz.c — deterministic fuzz of the recorder container writer (mov_write.c) and its H.264 inputs, under ASan/UBSan.
 *
 * Each access unit is built with valid start codes, then sometimes damaged. Paths are counted and must all be reached.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mov_write.h"

#define ROUNDS 2500u

static uint32_t g_rng;
static struct {
    unsigned begin_avc, begin_jpeg, begin_fail;
    unsigned pic_ok, pic_none, pic_err;
    unsigned end_ok, end_fail, drop;
    unsigned again_jpeg, again_reject;
    unsigned sets_chain;
    unsigned avc_key_idr, avc_key_p, avc_key_none;
    unsigned proto_sps, proto_pps;
    unsigned high_profile;
    unsigned sei_only;
    unsigned p_after_idr;
} g_hit;

static uint32_t rnd(uint32_t n)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng % n;
}

static void fill(uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rnd(256);
}

static void sc(uint8_t *b, size_t *n, const uint8_t *pay, size_t plen)
{
    b[(*n)++] = 0;
    b[(*n)++] = 0;
    b[(*n)++] = 1;
    memcpy(b + *n, pay, plen);
    *n += plen;
}

/* Minimal SPS/PPS/IDR/P slice set; profile byte at pay[1] for high-profile colr branch */
static size_t make_au(uint8_t *b, size_t cap, int profile, int with_idr, int with_p, int extra_nals)
{
    static const uint8_t pps[] = { 0x68, 0xce, 0x3c, 0x80 };
    uint8_t              sps[] = { 0x67, (uint8_t)profile, 0x42, 0x1f, 0x96, 0x54, 0x05, 0x01 };
    uint8_t              idr[] = { 0x65, 0x88, 0x84, 0x21, 0x09 };
    uint8_t              psl[] = { 0x41, 0x9a, 0x24, 0x6c, 0x0f, 0x16 };
    size_t               n = 0;
    if (cap < 64) return 0;
    sc(b, &n, sps, sizeof sps);
    sc(b, &n, pps, sizeof pps);
    if (with_idr) sc(b, &n, idr, sizeof idr);
    if (with_p) sc(b, &n, psl, sizeof psl);
    for (int k = 0; k < extra_nals; k++) {
        uint8_t sei[] = { 0x06, 0x05, (uint8_t)rnd(256), (uint8_t)rnd(256) };
        sc(b, &n, sei, sizeof sei);
    }
    if (rnd(8) == 0 && n + 4 < cap) { /* 4-byte start code */
        b[n++] = 0;
        b[n++] = 0;
        b[n++] = 0;
        b[n++] = 1;
        if (n + 2 <= cap) {
            b[n++] = 0x09;
            b[n++] = 0xf0;
        }
    }
    return n < cap ? n : cap - 1;
}

static size_t damage(uint8_t *b, size_t n)
{
    if (!rnd(4))
        for (unsigned k = 1u + rnd(3); k; k--) b[rnd((uint32_t)n)] = (uint8_t)rnd(256);
    if (!rnd(5) && n > 1) n = 1u + rnd((uint32_t)n);
    return n;
}

static char *tmp_path(void)
{
    char *p = strdup("/tmp/recfuzz-XXXXXX");
    assert(p);
    assert(mkstemp(p) >= 0);
    return p;
}

static void unlink_path(char *p)
{
    if (p) {
        unlink(p);
        free(p);
    }
}

static void touch_key(const uint8_t *p, size_t n)
{
    int k = mov_avc_key(p, n);
    if (k == 1) g_hit.avc_key_idr++;
    else if (k == 0)
        g_hit.avc_key_p++;
    else
        g_hit.avc_key_none++;
}

static void run_avc_round(void)
{
    uint8_t pay[4096];
    char   *path = tmp_path();
    unlink(path);
    mov_t m;
    const int w = (int)(2 + rnd(400));
    const int h = (int)(2 + rnd(400));
    if (mov_begin(&m, path, MOV_AVC, w, h, 60000u)) {
        g_hit.begin_fail++;
        unlink_path(path);
        return;
    }
    g_hit.begin_avc++;
    int profiles[] = { 0x42, 100, 122 };
    int prof = profiles[rnd(3)];
    if (prof != 0x42) g_hit.high_profile++;
    size_t n = make_au(pay, sizeof pay, prof, 1, (int)rnd(2), (int)rnd(4));
    n = damage(pay, n);
    uint8_t *exact = malloc(n);
    assert(exact);
    memcpy(exact, pay, n);
    touch_key(exact, n);
    const int r = mov_picture(&m, exact, n);
    if (r == 1)
        g_hit.pic_ok++;
    else if (r == 0)
        g_hit.pic_none++;
    else if (errno == EPROTO)
        g_hit.proto_sps++;
    else
        g_hit.pic_err++;
    free(exact);
    if (r == 1 && !rnd(3)) {
        n = make_au(pay, sizeof pay, prof, 0, 1, 0);
        n = damage(pay, n);
        if (mov_picture(&m, pay, n) == 1) g_hit.p_after_idr++;
    }
    if (!rnd(6)) {
        uint8_t sps2[] = { 0x00, 0x00, 0x01, 0x67, 0xff, 0x42, 0x1f, 0x96, 0x54 };
        if (mov_picture(&m, sps2, sizeof sps2) < 0 && errno == EPROTO) g_hit.proto_sps++;
    }
    if (!rnd(7)) {
        uint8_t pps2[] = { 0, 0, 1, 0x68, 0xff, 0xce, 0x3c, 0x80 };
        if (mov_picture(&m, pps2, sizeof pps2) < 0 && errno == EPROTO) g_hit.proto_pps++;
    }
    if (!rnd(5)) {
        uint8_t param_only[32];
        size_t  pn = make_au(param_only, sizeof param_only, 0x42, 0, 0, 0);
        if (mov_picture(&m, param_only, pn) == 0) g_hit.pic_none++;
    }
    if (!rnd(8)) {
        uint8_t sei[] = { 0, 0, 1, 0x06, 0x01, 0x02 };
        if (mov_picture(&m, sei, sizeof sei) == 0) g_hit.sei_only++;
    }
    if (mov_end(&m) == 0)
        g_hit.end_ok++;
    else
        g_hit.end_fail++;
    unlink_path(path);
}

static void run_jpeg_round(void)
{
    uint8_t pay[2048];
    char   *path = tmp_path();
    unlink(path);
    mov_t m;
    if (mov_begin(&m, path, MOV_JPEG, 1280, 720, 30000u)) {
        g_hit.begin_fail++;
        unlink_path(path);
        return;
    }
    g_hit.begin_jpeg++;
    fill(pay, sizeof pay);
    pay[0] = 0xff;
    pay[1] = (uint8_t)(rnd(2) ? 0xd8 : 0xd9);
    const size_t n = damage(pay, 64u + rnd(400));
    if (mov_picture(&m, pay, n) == 1) g_hit.pic_ok++;
    if (!rnd(2) && mov_again(&m) == 1) g_hit.again_jpeg++;
    if (mov_end(&m) == 0) g_hit.end_ok++;
    else g_hit.end_fail++;
    unlink_path(path);
}

static void run_chain(void)
{
    char *a = tmp_path(), *b = tmp_path();
    unlink(a);
    unlink(b);
    mov_t first, second;
    uint8_t pay[512];
    const size_t n = make_au(pay, sizeof pay, 0x42, 1, 0, 0);
    assert(mov_begin(&first, a, MOV_AVC, 640, 480, 60000u) == 0);
    g_hit.begin_avc++;
    assert(mov_picture(&first, pay, n) == 1);
    g_hit.pic_ok++;
    assert(mov_end(&first) == 0);
    g_hit.end_ok++;
    assert(mov_begin(&second, b, MOV_AVC, 640, 480, 60000u) == 0);
    g_hit.begin_avc++;
    mov_sets(&second, &first);
    g_hit.sets_chain++;
    assert(mov_picture(&second, pay, n) == 1);
    g_hit.pic_ok++;
    assert(mov_end(&second) == 0);
    g_hit.end_ok++;
    unlink_path(a);
    unlink_path(b);
}

static void boundaries(void)
{
    mov_t m;
    char  tmpl[] = "/tmp/recb-XXXXXX";
    assert(mkstemp(tmpl) >= 0);
    unlink(tmpl);
    assert(mov_begin(&m, tmpl, MOV_AVC, 0, 0, 60000u) < 0 && errno == EINVAL);
    assert(mov_begin(&m, tmpl, MOV_AVC, 640, 480, 0u) < 0 && errno == EINVAL);
    assert(mov_begin(&m, tmpl, MOV_JPEG, 640, 480, 60000u) == 0);
    assert(mov_again(&m) < 0);
    g_hit.again_reject++;
    mov_drop(&m);
    unlink(tmpl);
    assert(mov_avc_key(NULL, 0) == -1);
    uint8_t big[MOV_PS_MAX + 8];
    big[0] = big[1] = 0;
    big[2] = 1;
    memset(big + 3, 0x67, MOV_PS_MAX + 4);
    assert(mov_begin(&m, tmpl, MOV_AVC, 320, 240, 60000u) == 0);
    assert(mov_picture(&m, big, sizeof big) < 0 && errno == EPROTO);
    g_hit.proto_sps++;
    mov_drop(&m);
    unlink(tmpl);
}

static void regression_short_nal_at_end(void)
{
    /* Truncated buffer right after start code: nal() must not read past n */
    uint8_t b[] = { 0, 0, 1 };
    assert(mov_avc_key(b, sizeof b) == -1);
    mov_t m;
    char  tmpl[] = "/tmp/recr-XXXXXX";
    assert(mkstemp(tmpl) >= 0);
    unlink(tmpl);
    assert(mov_begin(&m, tmpl, MOV_AVC, 320, 240, 60000u) == 0);
    assert(mov_picture(&m, b, sizeof b) == 0);
    g_hit.sei_only++;
    mov_drop(&m);
    unlink(tmpl);
}

int main(void)
{
    static const uint32_t k_seeds[] = { 1u, 0xc0ffee00u, 0xdeadbeefu };
    boundaries();
    regression_short_nal_at_end();
    for (size_t s = 0; s < sizeof k_seeds / sizeof *k_seeds; s++) {
        g_rng = k_seeds[s];
        for (unsigned r = 0; r < ROUNDS; r++) {
            if (rnd(5) == 0)
                run_jpeg_round();
            else
                run_avc_round();
            if (!rnd(128)) run_chain();
            if (!rnd(256)) {
                char *path = tmp_path();
                unlink(path);
                mov_t m;
                if (mov_begin(&m, path, MOV_AVC, 64, 64, 1000u) == 0) {
                    g_hit.begin_avc++;
                    mov_drop(&m);
                    g_hit.drop++;
                }
                unlink_path(path);
            }
        }
    }
    printf("rec_fuzz: begin avc %u jpeg %u fail %u, pic ok %u none %u err %u, end ok %u fail %u drop %u, "
           "again jpeg %u reject %u, sets %u, avc_key idr %u p %u none %u, proto sps %u pps %u, high %u sei %u p2 %u\n",
           g_hit.begin_avc, g_hit.begin_jpeg, g_hit.begin_fail, g_hit.pic_ok, g_hit.pic_none, g_hit.pic_err,
           g_hit.end_ok, g_hit.end_fail, g_hit.drop, g_hit.again_jpeg, g_hit.again_reject, g_hit.sets_chain,
           g_hit.avc_key_idr, g_hit.avc_key_p, g_hit.avc_key_none, g_hit.proto_sps, g_hit.proto_pps, g_hit.high_profile,
           g_hit.sei_only, g_hit.p_after_idr);
    assert(g_hit.begin_avc && g_hit.begin_jpeg);
    assert(g_hit.pic_ok && g_hit.end_ok);
    assert(g_hit.again_jpeg && g_hit.sets_chain);
    assert(g_hit.avc_key_idr && g_hit.avc_key_p && g_hit.avc_key_none);
    assert(g_hit.proto_sps && g_hit.proto_pps && g_hit.high_profile);
    assert(g_hit.sei_only && g_hit.pic_none);
    assert(g_hit.p_after_idr || g_hit.pic_ok > 100u);
    puts("rec_fuzz: ok");
    return 0;
}