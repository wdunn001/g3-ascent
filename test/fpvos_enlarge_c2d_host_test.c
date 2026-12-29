/*
 * fpvos_enlarge_c2d_host_test.c — opening, closing, sizes and statistics of service/fpvos_enlarge.c,
 * against a stand-in for DJI's library.
 *
 * What is expected is what include/fpvos_enlarge.h says: pictures become `width` by 1080, rows go as
 * they are from from_y to to_y, not 0 is an error, the device is closed once if it was opened. The
 * parameter block is read by its field names only; its layout is not a subject of this test.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "../service/fpvos_enlarge.c" /* first: it asks the system headers for what it needs */

#undef NDEBUG
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

enum { TEST_ALARM_SEC = 300 };

static void on_alarm(int sig) {
    static const char msg[] = "fpvos_enlarge_c2d_host_test: time limit exceeded\n";
    (void)sig;
    if (write(2, msg, sizeof msg - 1u) < 0) _exit(125);
    _exit(124);
}

static int g_device, g_instance, g_from, g_to; /* only their addresses count */
static int g_open_rc, g_create_rc, g_draw_rc;
static uint32_t g_result;
static int g_draws, g_closes;
static c2d_rect g_want_crop, g_want_window;
static int g_want_rows; /* rows, not a whole picture */

/*
 * A clock that only the stand-in's draw advances, by g_draw_us. It starts just before a full
 * second, so that the first picture crosses it.
 */
static uint64_t g_now_us = 1999999u;
static uint32_t g_draw_us;

int clock_gettime(clockid_t id, struct timespec *t) {
    (void)id;
    t->tv_sec = (time_t)(g_now_us / 1000000u);
    t->tv_nsec = (long)(g_now_us % 1000000u) * 1000L;
    return 0;
}

int duss_hal_2d_device_open(void *cfg, void **dev);
int duss_hal_2d_device_close(void *dev);
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst);
int duss_hal_2d_draw(void *inst, void *param);

int duss_hal_2d_device_open(void *cfg, void **dev) {
    (void)cfg;
    *dev = &g_device; /* also if it fails */
    return g_open_rc;
}

int duss_hal_2d_device_close(void *dev) {
    assert(dev == &g_device);
    g_closes++;
    return 0;
}

int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst) {
    (void)cfg;
    assert(dev == &g_device);
    *inst = &g_instance;
    return g_create_rc;
}

static int same_rect(c2d_rect a, c2d_rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

int duss_hal_2d_draw(void *inst, void *param) {
    c2d_param *p = param;
    assert(inst == &g_instance);
    assert(p->plane[0].frame == &g_from && p->out == &g_to);
    assert(same_rect(p->window, g_want_window));
    if (g_want_rows) assert(same_rect(p->plane[0].crop, g_want_crop));
    g_draws++;
    g_now_us += g_draw_us;
    p->result = g_result;
    return g_draw_rc;
}

static void reset(void) {
    g_open_rc = g_create_rc = g_draw_rc = 0;
    g_result = 0u;
    g_draws = g_closes = 0;
    g_draw_us = 0u;
}

static int picture(fpvos_enlarge *e, uint32_t width) {
    g_want_rows = 0;
    g_want_window = (c2d_rect){ 0u, 0u, width, 1080u };
    return fpvos_enlarge_picture(e, &g_to, &g_from);
}

static int rows_of(fpvos_enlarge *e, int w, int from_y, int rows, int to_y) {
    g_want_rows = 1;
    g_want_crop = (c2d_rect){ 0u, (uint32_t)from_y, (uint32_t)w, (uint32_t)rows };
    g_want_window = (c2d_rect){ 0u, (uint32_t)to_y, (uint32_t)w, (uint32_t)rows };
    return fpvos_enlarge_rows(e, &g_to, &g_from, w, from_y, rows, to_y);
}

static void test_open_fail(void *hal) {
    fpvos_enlarge e;
    reset();
    memset(&e, 0xff, sizeof e);
    g_open_rc = -1;
    assert(fpvos_enlarge_open(&e, hal, 1440) == -1);
    fpvos_enlarge_close(&e);
    assert(g_closes == 0); /* it was never open */

    reset();
    memset(&e, 0xff, sizeof e);
    g_create_rc = -1;
    assert(fpvos_enlarge_open(&e, hal, 1920) == -1);
    fpvos_enlarge_close(&e);
    assert(g_closes == 1); /* it was: closed, and only once */

    /* Any other error is no engine either */
    reset();
    g_open_rc = 5;
    assert(fpvos_enlarge_open(&e, hal, 1920) == -1);
    reset();
    g_create_rc = 5;
    assert(fpvos_enlarge_open(&e, hal, 1920) == -1);
}

static void test_close(void *hal) {
    fpvos_enlarge e;
    reset();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0 && g_closes == 0);
    fpvos_enlarge_close(&e);
    fpvos_enlarge_close(&e);
    assert(g_closes == 1);
    /* and it can be opened again */
    assert(fpvos_enlarge_open(&e, hal, 1440) == 0);
    assert(picture(&e, 1440u) == 0 && g_draws == 1 && e.n == 1u);
    fpvos_enlarge_close(&e);
    assert(g_closes == 2);
}

static void test_picture_sizes(void *hal) {
    static const struct { int w, h; uint32_t width; } sizes[] = {
        { 1280, 720, 1920u }, { 1536, 864, 1920u }, { 960, 720, 1440u }, { 1152, 864, 1440u },
    };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        fpvos_enlarge e;
        reset();
        assert(fpvos_enlarge_open(&e, hal, fpvos_enlarge_width(sizes[i].w, sizes[i].h)) == 0);
        assert(e.width == sizes[i].width && e.n == 0u);
        assert(picture(&e, sizes[i].width) == 0 && g_draws == 1);
        fpvos_enlarge_close(&e);
    }
}

static void test_picture_stats(void *hal) {
    fpvos_enlarge e;
    reset();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    g_draw_us = 40000u;
    assert(picture(&e, 1920u) == 0);
    assert(e.n == 1u && e.us_sum == 40000u && e.us_worst == 40000u);
    g_draw_us = 2000u;
    assert(picture(&e, 1920u) == 0);
    assert(e.n == 2u && e.us_sum == 42000u && e.us_worst == 40000u);

    /* Failed pictures are not counted, however long they took */
    g_draw_us = 90000u;
    g_draw_rc = -5;
    assert(picture(&e, 1920u) != 0);
    g_draw_rc = 0;
    g_result = 7u;
    assert(picture(&e, 1920u) != 0);
    assert(e.n == 2u && e.us_sum == 42000u && e.us_worst == 40000u);

    /* A good one after them counts only its own time, and rows are not pictures */
    g_result = 0u;
    g_draw_us = 50000u;
    assert(picture(&e, 1920u) == 0);
    assert(rows_of(&e, 100, 0, 50, 200) == 0);
    assert(e.n == 3u && e.us_sum == 92000u && e.us_worst == 50000u);
    fpvos_enlarge_close(&e);
}

static void test_picture_sum_past_32_bits(void *hal) {
    fpvos_enlarge e;
    reset();
    assert(fpvos_enlarge_open(&e, hal, 1920) == 0);
    g_draw_us = 3000000000u;
    for (int i = 0; i < 3; i++) assert(picture(&e, 1920u) == 0);
    assert(e.n == 3u && e.us_sum == UINT64_C(9000000000) && e.us_worst == 3000000000u);
    fpvos_enlarge_close(&e);
}

/* Every even width and number of rows up to the panel's, from the top and to the bottom and the other way round */
static void test_rows_all_even_sizes(void *hal) {
    fpvos_enlarge e;
    int calls = 0;
    reset();
    assert(fpvos_enlarge_open(&e, hal, 0) == 0);
    for (int w = 2; w <= FPVOS_ENLARGE_TO_W; w += 2) {
        for (int rows = 2; rows <= FPVOS_ENLARGE_TO_H; rows += 2) {
            const int rest = FPVOS_ENLARGE_TO_H - rows;
            assert(rows_of(&e, w, 0, rows, rest) == 0);
            assert(rows_of(&e, w, rest, rows, 0) == 0);
            calls += 2;
        }
    }
    assert(g_draws == calls && e.n == 0u);
    fpvos_enlarge_close(&e);
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(TEST_ALARM_SEC);
    void *hal = dlopen(NULL, RTLD_NOW);
    assert(hal);
    test_open_fail(hal);
    test_close(hal);
    test_picture_sizes(hal);
    test_picture_stats(hal);
    test_picture_sum_past_32_bits(hal);
    test_rows_all_even_sizes(hal);
    printf("fpvos_enlarge_c2d_host_test: ok\n");
    return 0;
}
