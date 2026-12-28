/* sim.c: see sim.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "sim.h"

#include <execinfo.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

enum { THREADS = 128, EVENTS = 4096, STACK = 4 << 20 };

typedef struct {
    int used, done, waiting, woken;
    sim_side side;
    char name[24];
    void *(*fn)(void *);
    void *arg;
    const void *on;
    sim_t at;                 /* when it goes on; < 0: only if woken */
    uint64_t turn;            /* those of the same time go in the order they came */
    ucontext_t ctx;
    void *stack;
} thread;
typedef struct { sim_t at; uint64_t turn; void (*fn)(void *); void *arg; } event;

static thread g_th[THREADS];
static thread *g_cur;
static ucontext_t g_main;
static sim_t g_now, g_next = INT64_MAX; /* g_next: when anything else is due */
static uint64_t g_turn;
static event g_ev[EVENTS];              /* a heap */
static int g_events, g_stop;
void (*sim_on_line)(sim_side, const char *);

sim_t sim_now(void) { return g_now; }
sim_side sim_current_side(void) { return g_cur ? g_cur->side : SIM_WORLD; }
const char *sim_current_name(void) { return g_cur ? g_cur->name : "world"; }

static int before(const event *a, const event *b) { return a->at < b->at || (a->at == b->at && a->turn < b->turn); }

void sim_at(sim_t when, void (*fn)(void *), void *arg) {
    if (g_events == EVENTS) { fprintf(stderr, "sim: too many events\n"); abort(); }
    if (when < g_now) when = g_now;
    int i = g_events++;
    const event e = { when, ++g_turn, fn, arg };
    for (; i && before(&e, &g_ev[(i - 1) / 2]); i = (i - 1) / 2) g_ev[i] = g_ev[(i - 1) / 2];
    g_ev[i] = e;
    if (when < g_next) g_next = when;
}

static event pop(void) {
    const event top = g_ev[0], last = g_ev[--g_events];
    int i = 0;
    for (int c; (c = 2 * i + 1) < g_events; i = c) {
        if (c + 1 < g_events && before(&g_ev[c + 1], &g_ev[c])) c++;
        if (!before(&g_ev[c], &last)) break;
        g_ev[i] = g_ev[c];
    }
    g_ev[i] = last;
    return top;
}

/* The models take addresses below 4 GB, where the chips have theirs, and the heap of a program that is not position independent begins anywhere in
 * the first GB: again until it is out of the way of all of them. (setarch -R would do it too; docker does not allow that.) */
__attribute__((constructor)) static void heap_elsewhere(int argc, char **argv) {
    const unsigned long at = (unsigned long)sbrk(0), stacks = 0x10000000ul + (unsigned long)THREADS * STACK;
    const char *tries = getenv("SITL_HEAP_TRIES");
    char n[12];
    (void)argc;
    if (at >= stacks && at < 0x3c000000ul) return;
    snprintf(n, sizeof n, "%d", tries ? atoi(tries) + 1 : 1);
    if (atoi(n) > 500) { fprintf(stderr, "sim: no place for the heap (%lx)\n", at); abort(); }
    setenv("SITL_HEAP_TRIES", n, 1);
    execv("/proc/self/exe", argv);
    abort();
}

static void trampoline(void) {
    thread *t = g_cur;
    t->fn(t->arg);
    sim_exit_thread();
}

void *sim_spawn(sim_side side, const char *name, void *(*fn)(void *), void *arg) {
    for (int i = 0; i < THREADS; i++) {
        thread *t = &g_th[i];
        if (t->used) continue;
        if (!t->stack) {
            /* where firmware for a 32-bit chip can have a pointer to it, below what it takes for memory of the chip's */
            void *const at = (void *)(0x10000000ul + (unsigned long)(t - g_th) * STACK);
            t->stack = mmap(at, STACK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
            if (t->stack != at) abort();
            (void)mprotect(t->stack, 4096, PROT_NONE);
        }
        void *stack = t->stack;
        memset(t, 0, sizeof *t);
        t->stack = stack, t->used = 1, t->side = side, t->fn = fn, t->arg = arg, t->at = g_now, t->turn = ++g_turn;
        snprintf(t->name, sizeof t->name, "%s", name);
        getcontext(&t->ctx);
        t->ctx.uc_stack.ss_sp = stack;
        t->ctx.uc_stack.ss_size = STACK;
        makecontext(&t->ctx, trampoline, 0);
        g_next = g_now;
        return t;
    }
    fprintf(stderr, "sim: too many threads\n");
    abort();
}

int sim_done(void *thread_) { return ((thread *)thread_)->done; }

void sim_exit_thread(void) {
    thread *t = g_cur;
    t->done = 1;
    sim_wake(t);
    t->used = 0; /* the stack is used again by the next one; we are off it with the switch */
    swapcontext(&t->ctx, &g_main);
}

void sim_kill_side(sim_side side) {
    for (int i = 0; i < THREADS; i++) if (g_th[i].used && g_th[i].side == side && &g_th[i] != g_cur) g_th[i].used = 0, g_th[i].done = 1;
}

static void away(void) { swapcontext(&g_cur->ctx, &g_main); }

void sim_sleep(sim_t dt) {
    g_cur->at = g_now + (dt < 0 ? 0 : dt), g_cur->turn = ++g_turn;
    away();
}
void sim_spend(sim_t dt) {
    if (!g_cur) return; /* something that happens, not a thread */
    if (g_now + dt < g_next && !g_stop) { g_now += dt; return; }
    sim_sleep(dt);
}
int sim_wait(const void *on, sim_t until) {
    g_cur->on = on, g_cur->woken = 0, g_cur->at = until, g_cur->turn = ++g_turn;
    away();
    g_cur->on = NULL;
    return g_cur->woken;
}
void sim_wake(const void *on) {
    for (int i = 0; i < THREADS; i++) {
        thread *t = &g_th[i];
        if (!t->used || t->on != on) continue;
        t->on = NULL, t->woken = 1, t->at = g_now, t->turn = ++g_turn;
        g_next = g_now;
    }
}
void sim_stop(void) { g_stop = 1, g_next = g_now; }

/* Where it was when it fell over: addr2line knows the lines */
static void fell(int sig, siginfo_t *info, void *context) {
    void *at[40];
    char text[200];
    const ucontext_t *c = context;
    const int n = snprintf(text, sizeof text, "sim: signal %d at %p, code at %llx, in %s, %.6f s\n", sig, info->si_addr, (long long)c->uc_mcontext.gregs[REG_RIP],
                           sim_current_name(), (double)g_now / 1e12);
    (void)!write(2, text, (size_t)n);
    backtrace_symbols_fd(at, backtrace(at, 40), 2);
    _exit(3);
}

void sim_run(sim_t until) {
    static int ready;
    if (!ready) {
        static char stack[65536];
        const stack_t alt = { .ss_sp = stack, .ss_size = sizeof stack };
        struct sigaction a = { .sa_sigaction = fell, .sa_flags = SA_SIGINFO | SA_ONSTACK };
        sigaltstack(&alt, NULL);
        sigaction(SIGSEGV, &a, NULL), sigaction(SIGBUS, &a, NULL), sigaction(SIGABRT, &a, NULL), sigaction(SIGFPE, &a, NULL);
        setvbuf(stdout, NULL, _IOLBF, 0);
        ready = 1;
    }
    g_stop = 0;
    while (!g_stop) {
        thread *t = NULL, *second = NULL;
        for (int i = 0; i < THREADS; i++) {
            thread *c = &g_th[i];
            if (!c->used || c->at < 0) continue;
            if (!t || c->at < t->at || (c->at == t->at && c->turn < t->turn)) second = t, t = c;
            else if (!second || c->at < second->at) second = c;
        }
        const sim_t ev = g_events ? g_ev[0].at : INT64_MAX;
        if ((t ? t->at : INT64_MAX) > until && ev > until) { g_now = until; return; }
        if (g_events && (!t || ev < t->at || (ev == t->at && g_ev[0].turn < t->turn))) {
            const event e = pop();
            if (e.at > g_now) g_now = e.at;
            g_cur = NULL;
            e.fn(e.arg);
            continue;
        }
        if (!t) { fprintf(stderr, "sim: nothing left to happen\n"); return; }
        if (t->at > g_now) g_now = t->at;
        g_next = second && second->at < ev ? second->at : ev;
        if (until < g_next) g_next = until;
        t->at = -1;
        g_cur = t;
        swapcontext(&g_main, &t->ctx);
        g_cur = NULL;
    }
}

static const char *const k_side[SIM_SIDES] = { "world", "goggle", "goggle-ap", "air", "air-radio" };

void sim_log(const char *fmt, ...) {
    static int on = -1;
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (on < 0) on = getenv("SITL_LOG") != NULL;
    if (on) fprintf(stderr, "%11.6f %-9s %s\n", (double)g_now / 1e12, k_side[sim_current_side()], text);
    if (sim_on_line) sim_on_line(sim_current_side(), text);
}

void sim_out(sim_side side, const char *text, int n) {
    static char line[SIM_SIDES][2048];
    static int len[SIM_SIDES];
    static int on = -1;
    if (on < 0) on = getenv("SITL_LOG") != NULL;
    for (int i = 0; i < n; i++) {
        if (text[i] != '\n' && len[side] < (int)sizeof line[side] - 1) { line[side][len[side]++] = text[i]; continue; }
        line[side][len[side]] = 0;
        len[side] = 0;
        if (on) fprintf(stderr, "%11.6f %-9s | %s\n", (double)g_now / 1e12, k_side[side], line[side]);
        if (sim_on_line) sim_on_line(side, line[side]);
    }
}

static uint32_t g_rand = 1u;
void sim_seed(uint32_t seed) { g_rand = seed ? seed : 1u; }
uint32_t sim_rand(void) { return g_rand ^= g_rand << 13, g_rand ^= g_rand >> 17, g_rand ^= g_rand << 5; }
double sim_uniform(void) { return sim_rand() / 4294967296.0; }

void sim_fresh(char *from, char *to) {
    static struct { char *from, *kept; } g_kept[16];
    const size_t n = (size_t)(to - from);
    for (int i = 0; i < 16; i++) {
        if (g_kept[i].from == from) { memcpy(from, g_kept[i].kept, n); return; }
        if (g_kept[i].from) continue;
        g_kept[i].from = from;
        if (!(g_kept[i].kept = malloc(n + 1u))) abort();
        memcpy(g_kept[i].kept, from, n);
        return;
    }
    abort();
}
