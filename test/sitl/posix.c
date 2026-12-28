/* posix.c: see posix.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "posix.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

enum { FDS = 1024, ENVS = 48, THREADS = 128 };
static struct { sh_process p; int runs, status; int (*fn)(int, char **); int argc; char *argv[24]; char *env[ENVS][2]; } g_proc[SIM_SIDES];
static struct { uint8_t side, device; } g_fd[FDS];     /* side + 1; opened by a process here */
#define ME (&g_proc[sim_current_side()])

/* ---- files ---- */

char *sh_path(const char *root, const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s%s", root, path);
    return out;
}
static const char *where(const char *path, char out[600]) {
    const char *root = ME->p.root;
    if (path[0] != '/' || !root || !strncmp(path, root, strlen(root)) || !strncmp(path, "/proc/self", 10)) return path;
    return sh_path(root, path, out, 600);
}
void sh_file(const char *root, const char *path, const void *data, size_t n) {
    char p[600];
    sh_path(root, path, p, sizeof p);
    for (char *s = p + 1; (s = strchr(s, '/')); s++) { *s = 0; (void)mkdir(p, 0755); *s = '/'; }
    FILE *f = fopen(p, "wb");
    if (!f || fwrite(data, 1, n, f) != n) { perror(p); abort(); }
    fclose(f);
}
static int mine(int fd, int device) {
    if (fd >= 0 && fd < FDS) g_fd[fd].side = (uint8_t)(sim_current_side() + 1), g_fd[fd].device = (uint8_t)device;
    return fd;
}
static int open_as(const char *path, int flags, mode_t mode) {
    char p[600];
    const int d = path[0] == '/' && ME->p.device ? ME->p.device(path) : 0;
    if (d < 0) return -1;
    if (d) return mine(open("/dev/null", O_RDWR | O_CLOEXEC), d);
    return mine(open(where(path, p), flags, mode), 0);
}
int sh_open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    const mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0;
    va_end(ap);
    return open_as(path, flags, mode);
}
int sh_close(int fd) {
    if (fd >= 0 && fd < FDS) {
        if (g_fd[fd].device && ME->p.closed) ME->p.closed(fd);
        g_fd[fd].side = 0;
    }
    return close(fd);
}
FILE *sh_fopen(const char *path, const char *mode) {
    char p[600];
    FILE *f = fopen(where(path, p), mode);
    if (f) (void)mine(fileno(f), 0);
    return f;
}
int sh_fclose(FILE *f) {
    const int fd = fileno(f);
    if (fd >= 0 && fd < FDS) g_fd[fd].side = 0;
    return fclose(f);
}
int sh_access(const char *path, int m) { char p[600]; return access(where(path, p), m); }
int sh_stat(const char *path, struct stat *s) { char p[600]; return stat(where(path, p), s); }
int sh_unlink(const char *path) { char p[600]; return unlink(where(path, p)); }
int sh_remove(const char *path) { char p[600]; return remove(where(path, p)); }
int sh_mkdir(const char *path, mode_t m) { char p[600]; return mkdir(where(path, p), m); }
int sh_rename(const char *a, const char *b) { char p[600], q[600]; return rename(where(a, p), where(b, q)); }
ssize_t sh_readlink(const char *path, char *out, size_t cap) { char p[600]; return !strncmp(path, "/proc/self", 10) ? (errno = ENOENT, -1) : readlink(where(path, p), out, cap); }
DIR *sh_opendir(const char *path) { char p[600]; return opendir(where(path, p)); }

int sh_lstat(const char *path, struct stat *s) { char p[600]; return lstat(where(path, p), s); }
int sh_mkstemp(char *path) {
    char p[600];
    if (where(path, p) == path) return mine(mkstemp(path), 0);
    const int fd = mkstemp(p);
    memcpy(path + strlen(path) - 6, p + strlen(p) - 6, 6);
    return mine(fd, 0);
}
int sh_device(int fd) { return fd >= 0 && fd < FDS ? g_fd[fd].device : 0; }
ssize_t sh_read(int fd, void *out, size_t n) { return sh_device(fd) && ME->p.read ? ME->p.read(fd, out, n) : read(fd, out, n); }
ssize_t sh_write(int fd, const void *data, size_t n) { return sh_device(fd) && ME->p.write ? ME->p.write(fd, data, n) : write(fd, data, n); }

int sh_ioctl(int fd, unsigned long what, ...) {
    va_list ap;
    va_start(ap, what);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd >= 0 && fd < FDS && g_fd[fd].device && ME->p.ioctl) return ME->p.ioctl(fd, what, arg);
    errno = ENOTTY;
    return -1;
}
int sh_poll(struct pollfd *p, nfds_t n, int ms) {
    const sim_t until = ms < 0 ? -1 : sim_now() + ms * SIM_MS;
    if (n == 1 && p->fd >= 0 && p->fd < FDS && g_fd[p->fd].device && ME->p.poll) {
        const int r = ME->p.poll(p->fd, p->events, until);
        p->revents = r > 0 ? p->events : r < 0 ? POLLERR : 0;
        return r != 0;
    }
    /* a real descriptor: looked at each ms */
    for (;;) {
        const int r = poll(p, n, 0);
        if (r || (until >= 0 && sim_now() >= until)) return r;
        sim_sleep(SIM_MS);
    }
}
/* One device, to read from: what the air unit's encoder needs */
int sh_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t) {
    (void)w, (void)e;
    const sim_t until = t ? sim_now() + (sim_t)t->tv_sec * SIM_S + t->tv_usec * SIM_US : -1;
    for (int fd = 0; fd < n; fd++) if (FD_ISSET(fd, r)) {
        if (!sh_device(fd) || !ME->p.poll) abort();
        if (ME->p.poll(fd, POLLIN, until) > 0) return 1;
        FD_CLR(fd, r);
        return 0;
    }
    return 0;
}

/* ---- standard output ---- */

static ssize_t to_log(void *side, const char *text, size_t n) { sim_out((sim_side)(intptr_t)side, text, (int)n); return (ssize_t)n; }
FILE *sh_goggle_out, *sh_goggle_err, *sh_air_out, *sh_air_err; /* (standard error is the same file: an object's names can only be changed to different ones) */
static FILE *out_of(sim_side s) {
    FILE **f = s == SIM_AIR_HOST ? &sh_air_out : &sh_goggle_out;
    if (!*f) {
        *f = fopencookie((void *)(intptr_t)s, "w", (cookie_io_functions_t){ .write = to_log });
        setvbuf(*f, NULL, _IOLBF, 1024);
        *(s == SIM_AIR_HOST ? &sh_air_err : &sh_goggle_err) = *f;
    }
    return *f;
}
int sh_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = vfprintf(out_of(sim_current_side()), fmt, ap);
    va_end(ap);
    return n;
}
int sh_puts(const char *s) { return fprintf(out_of(sim_current_side()), "%s\n", s); }
int sh_putchar(int c) { return fputc(c, out_of(sim_current_side())); }
void sh_perror(const char *s) { fprintf(out_of(sim_current_side()), "%s: %s\n", s, strerror(errno)); }

/* ---- time ---- */

#define EPOCH 1800000000ll
double sh_wall(void) { return (double)EPOCH + (double)sim_now() / 1e12; }
int sh_clock_gettime(clockid_t id, struct timespec *t) {
    const sim_t n = sim_now() / 1000 + (id == CLOCK_REALTIME ? EPOCH : 1000ll) * 1000000000ll;
    t->tv_sec = n / 1000000000ll, t->tv_nsec = n % 1000000000ll;
    return 0;
}
time_t sh_time(time_t *t) { const time_t n = (time_t)(EPOCH + sim_now() / SIM_S); if (t) *t = n; return n; }
int sh_gettimeofday(struct timeval *t, void *z) { struct timespec s; (void)z; sh_clock_gettime(CLOCK_REALTIME, &s); t->tv_sec = s.tv_sec, t->tv_usec = s.tv_nsec / 1000; return 0; }
int sh_usleep(useconds_t us) { sim_sleep((sim_t)us * SIM_US); return 0; }
unsigned sh_sleep(unsigned s) { sim_sleep((sim_t)s * SIM_S); return 0; }
int sh_nanosleep(const struct timespec *t, struct timespec *left) { (void)left; sim_sleep((sim_t)t->tv_sec * SIM_S + t->tv_nsec * SIM_NS); return 0; }
static sim_t due(clockid_t id, const struct timespec *t) {
    struct timespec n;
    sh_clock_gettime(id, &n);
    const sim_t d = ((sim_t)t->tv_sec - n.tv_sec) * SIM_S + ((sim_t)t->tv_nsec - n.tv_nsec) * SIM_NS;
    return sim_now() + (d > 0 ? d : 0);
}
int sh_clock_nanosleep(clockid_t id, int flags, const struct timespec *t, struct timespec *left) {
    if (!(flags & TIMER_ABSTIME)) return sh_nanosleep(t, left);
    sim_sleep(due(id, t) - sim_now());
    return 0;
}

/* ---- threads ---- */

typedef struct { void *(*fn)(void *); void *arg, *result, *thread; int used, detached, joined, over; } begun;
static begun g_begun[THREADS * 4];
static uint32_t g_next;
static void *begin(void *p) {
    begun *b = p;
    b->result = b->fn(b->arg);
    b->over = 1;
    sim_wake(b);
    if (b->detached) b->used = 0;
    return NULL;
}
int sh_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    for (int i = 0; i < THREADS * 4; i++) {
        begun *b = &g_begun[g_next++ % (THREADS * 4)];
        if (b->used) continue;
        int state = PTHREAD_CREATE_JOINABLE;
        if (a) pthread_attr_getdetachstate(a, &state);
        *b = (begun){ .fn = fn, .arg = arg, .used = 1 + (int)sim_current_side(), .detached = state == PTHREAD_CREATE_DETACHED };
        *t = (pthread_t)(uintptr_t)b;
        b->thread = sim_spawn(sim_current_side(), "thread", begin, b);
        return 0;
    }
    return EAGAIN;
}
int sh_pthread_join(pthread_t t, void **result) {
    begun *b = (begun *)(uintptr_t)t;
    while (!b->over) (void)sim_wait(b, -1);
    if (result) *result = b->result;
    b->used = 0;
    return 0;
}
int sh_pthread_detach(pthread_t t) { begun *b = (begun *)(uintptr_t)t; b->detached = 1; if (b->over) b->used = 0; return 0; }
pthread_t sh_pthread_self(void) { return (pthread_t)1; }
int sh_pthread_setname_np(pthread_t t, const char *n) { (void)t, (void)n; return 0; }
int sh_pthread_setschedparam(pthread_t t, int p, const struct sched_param *s) { (void)t, (void)p, (void)s; return 0; }
int sh_pthread_sigmask(int how, const sigset_t *s, sigset_t *o) { (void)how, (void)s, (void)o; return 0; }

/* In the mutex's own memory, where the static initialisers leave zeros */
#define HELD(m) (*(int *)(void *)(m))
int sh_pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) { (void)a; memset(m, 0, sizeof *m); return 0; }
int sh_pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
int sh_pthread_mutex_lock(pthread_mutex_t *m) { while (HELD(m)) (void)sim_wait(m, -1); HELD(m) = 1; return 0; }
int sh_pthread_mutex_trylock(pthread_mutex_t *m) { if (HELD(m)) return EBUSY; HELD(m) = 1; return 0; }
int sh_pthread_mutex_unlock(pthread_mutex_t *m) { HELD(m) = 0; sim_wake(m); return 0; }
/* (the clock of a condition: where its attributes went) */
#define CLOCK(c) (*(int *)(void *)(c))
int sh_pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) {
    clockid_t id = CLOCK_REALTIME;
    if (a) pthread_condattr_getclock(a, &id);
    memset(c, 0, sizeof *c);
    CLOCK(c) = (int)id;
    return 0;
}
int sh_pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
int sh_pthread_cond_signal(pthread_cond_t *c) { sim_wake(c); return 0; } /* (all: a waiter has to look again anyway) */
int sh_pthread_cond_broadcast(pthread_cond_t *c) { sim_wake(c); return 0; }
int sh_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    (void)sh_pthread_mutex_unlock(m);
    (void)sim_wait(c, -1);
    return sh_pthread_mutex_lock(m);
}
int sh_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t) {
    (void)sh_pthread_mutex_unlock(m);
    const int woken = sim_wait(c, due((clockid_t)CLOCK(c), t));
    (void)sh_pthread_mutex_lock(m);
    return woken ? 0 : ETIMEDOUT;
}
int sh_sched_setscheduler(pid_t p, int policy, const struct sched_param *s) { (void)p, (void)policy, (void)s; return 0; }
int sh_setpriority(int which, id_t who, int prio) { (void)which, (void)who, (void)prio; return 0; }
int sh_sched_setaffinity(pid_t p, size_t n, const void *s) { (void)p, (void)n, (void)s; return 0; }

/* ---- the process ---- */

void sh_setenv(sim_side side, const char *name, const char *value) {
    int to = -1;
    for (int i = ENVS - 1; i >= 0; i--) {
        if (!g_proc[side].env[i][0]) to = to < 0 || g_proc[side].env[to][0] == NULL ? i : to;
        else if (!strcmp(g_proc[side].env[i][0], name)) { to = i; break; }
    }
    if (to < 0) abort();
    g_proc[side].env[to][0] = value ? strdup(name) : NULL;
    g_proc[side].env[to][1] = value ? strdup(value) : NULL;
}
char *sh_getenv(const char *name) {
    for (int i = 0; i < ENVS; i++) if (ME->env[i][0] && !strcmp(ME->env[i][0], name)) return ME->env[i][1];
    return NULL;
}
static void over(sim_side side, int status) {
    if (!g_proc[side].runs) return;
    g_proc[side].runs = 0, g_proc[side].status = status;
    if (side == SIM_GOGGLE_HOST || side == SIM_AIR_HOST) fflush(out_of(side));
    for (int i = 0; i < FDS; i++) if (g_fd[i].side == side + 1) {
        if (g_fd[i].device && g_proc[side].p.closed) g_proc[side].p.closed(i);
        g_fd[i].side = 0;
        (void)close(i);
    }
    for (int i = 0; i < THREADS * 4; i++) if (g_begun[i].used == 1 + (int)side) g_begun[i].used = 0;
    sim_kill_side(side);
}
_Noreturn void sh_exit(int status) {
    over(sim_current_side(), status);
    sim_exit_thread();
    abort();
}
_Noreturn void sh__exit(int status) { sh_exit(status); }
int sh_fork(void) { errno = ENOSYS; return -1; }
int sh_kill_(pid_t p, int sig) { (void)p, (void)sig; return 0; }
int sh_system(const char *what) { return ME->p.system ? ME->p.system(what) : -1; }
void *sh_dlsym(void *lib, const char *name) { (void)lib; return ME->p.symbol ? ME->p.symbol(name) : NULL; }
int sh_prctl(int what, ...) { (void)what; return 0; }
long sh_syscall(long what, ...) { (void)what; return 0; }
int sh_socket(int family, int type, int c) {
    (void)c;
    if (ME->p.sent && family == AF_UNIX && type == SOCK_DGRAM) return mine(open("/dev/null", O_RDWR | O_CLOEXEC), 255);
    errno = EACCES; /* no network */
    return -1;
}
ssize_t sh_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *to, socklen_t len) {
    (void)flags, (void)len;
    if (sh_device(fd) != 255) { errno = ENOTSOCK; return -1; }
    return ME->p.sent(((const struct sockaddr_un *)(const void *)to)->sun_path, data, n);
}
pid_t sh_waitpid(pid_t p, int *s, int o) { (void)p, (void)s, (void)o; errno = ECHILD; return -1; }
void *sh_signal(int sig, void *fn) { (void)sig, (void)fn; return NULL; }
int sh_sigaction(int sig, const void *a, void *b) { (void)sig, (void)a, (void)b; return 0; }

static void *run(void *side) {
    const int s = (int)(intptr_t)side;
    sh_exit(g_proc[s].fn(g_proc[s].argc, g_proc[s].argv));
    return NULL;
}
void sh_start(sim_side side, const sh_process *p, const char *name, int (*fn)(int, char **), int argc, char **argv) {
    sh_kill(side);
    (void)out_of(side);
    g_proc[side].p = *p, g_proc[side].runs = 1, g_proc[side].fn = fn, g_proc[side].argc = argc;
    if (argc > 23) abort();
    for (int i = 0; i < argc; i++) g_proc[side].argv[i] = strdup(argv[i]);
    g_proc[side].argv[argc] = NULL;
    sim_spawn(side, name, run, (void *)(intptr_t)side);
}
int sh_running(sim_side side) { return g_proc[side].runs; }
int sh_status(sim_side side) { return g_proc[side].status; }
void sh_kill(sim_side side) { over(side, 256); }
