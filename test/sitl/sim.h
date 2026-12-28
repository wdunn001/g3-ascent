/*
 * sim.h: the simulated clock and the threads on it.
 *
 * Every thread of every part (the goggle's processes, its radio's cores, the air unit's processes and its radio) is a coroutine of one
 * real thread, and time moves only when all of them wait: a run is the same every time, however busy the machine is. What a processor's
 * work costs is said with sim_spend(), by the parts whose timing matters; the rest works in no time.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_SIM_H
#define SITL_SIM_H

#include <stdint.h>

typedef int64_t sim_t; /* picoseconds */
#define SIM_NS 1000ll
#define SIM_US 1000000ll
#define SIM_MS 1000000000ll
#define SIM_S  1000000000000ll

typedef enum { SIM_WORLD, SIM_GOGGLE_HOST, SIM_GOGGLE_AP, SIM_AIR_HOST, SIM_AIR_RADIO, SIM_SIDES } sim_side;

sim_t sim_now(void);
sim_side sim_current_side(void);                    /* whose thread is running */
const char *sim_current_name(void);
/* A thread. sim_kill_side() ends all threads of a side but the caller, wherever they are, and forgets their locks. */
void *sim_spawn(sim_side side, const char *name, void *(*fn)(void *), void *arg);
void  sim_kill_side(sim_side side);
int   sim_done(void *thread);
void  sim_exit_thread(void);
/* Something to happen, not on a thread: it must not wait */
void  sim_at(sim_t when, void (*fn)(void *), void *arg);
void  sim_sleep(sim_t dt);
void  sim_spend(sim_t dt);                          /* the caller's processor is busy for so long */
/* Wait until sim_wake() for the same address, or until `until` (< 0: for ever). Returns 1 if woken, 0 if the time is over. */
int   sim_wait(const void *on, sim_t until);
void  sim_wake(const void *on);
void  sim_run(sim_t until);                         /* from main: until then, or until sim_stop() */
void  sim_stop(void);

/* A line of the log: when, who, what. SITL_LOG=1 shows them as they come. */
void  sim_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* The log of a side's standard output, line by line, to whoever wants to look for something in it */
extern void (*sim_on_line)(sim_side side, const char *line);
void  sim_out(sim_side side, const char *text, int n);

/* A side's memory as it was when the program began: kept at the first call (nothing of the side has run yet, but its constructors have), put back
 * at the later ones. For the sections that build.sh gives each side. */
void  sim_fresh(char *from, char *to);
#define SIM_FRESH(side) do { \
        extern char __start_##side##_data[], __stop_##side##_data[], __start_##side##_bss[], __stop_##side##_bss[]; \
        sim_fresh(__start_##side##_data, __stop_##side##_data); \
        sim_fresh(__start_##side##_bss, __stop_##side##_bss); \
    } while (0)

uint32_t sim_rand(void);
void     sim_seed(uint32_t seed);
double   sim_uniform(void);                         /* 0 .. 1 */

#endif
