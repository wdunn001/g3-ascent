/*
 * posix.h: what a process of either side finds instead of libc's own threads, clocks, files and standard output: the simulated clock and
 * threads (sim.h), a directory of its own for all absolute paths, and an environment of its own. build.sh points the objects' calls here
 * (pthread_create becomes sh_pthread_create, and so on): their sources are compiled as they are.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_POSIX_H
#define SITL_POSIX_H

#include <poll.h>
#include <stddef.h>

#include "sim.h"

/* A process: everything of its side goes when it ends, but the files */
typedef struct {
    const char *root;                               /* "/data/x" is root/data/x */
    int (*ioctl)(int fd, unsigned long what, void *arg); /* for the descriptors that sh_device() has given; -1 and errno */
    int (*poll)(int fd, short events, sim_t until);
    int (*device)(const char *path);                /* 0: the path is no device; its number (1 .. 255); -1: one that is not there (errno) */
    void (*closed)(int fd);
    long (*read)(int fd, void *out, size_t cap);
    long (*write)(int fd, const void *data, size_t n);
    long (*sent)(const char *path, const void *data, size_t n); /* a datagram to a socket of that name; NULL: there are no sockets at all */
    int (*system)(const char *command);             /* NULL: there is no shell */
    void *(*symbol)(const char *name);              /* dlsym() */
} sh_process;
void sh_start(sim_side side, const sh_process *p, const char *name, int (*main_fn)(int, char **), int argc, char **argv);
int  sh_device(int fd);                             /* the number that device() gave its path, 0: a file */
int  sh_running(sim_side side);
int  sh_status(sim_side side);                      /* what it returned; 256: ended by sh_kill() */
void sh_kill(sim_side side);                        /* at once, as SIGKILL or no more power */
void sh_setenv(sim_side side, const char *name, const char *value); /* NULL: not there. For the processes begun later, too */
/* A file of the side's: written, made with its directories */
void sh_file(const char *root, const char *path, const void *data, size_t n);
char *sh_path(const char *root, const char *path, char *out, size_t cap);
double sh_wall(void);                               /* s, CLOCK_REALTIME */
#endif
