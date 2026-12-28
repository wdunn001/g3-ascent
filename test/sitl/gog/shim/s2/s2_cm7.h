/* The bridge's processor as gog/radio.c has it: its cycle counter moves the simulated clock, and what it has written to the DSP, the L1C or
 * the timer is looked at where the real code puts a barrier.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef S2_CM7_H
#define S2_CM7_H
#include <stdint.h>
void     gog_barrier(void);
uint32_t gog_cycles(void);
static inline void cm7_dsb(void) { gog_barrier(); }
static inline void cm7_isb(void) { __asm__ volatile("" ::: "memory"); }
static inline void cm7_dmb(void) { __asm__ volatile("" ::: "memory"); }
static inline void cm7_nop(void) { (void)gog_cycles(); }
static inline void cm7_dwt_init(void) { }
static inline uint32_t cm7_cycles(void) { return gog_cycles(); }
#endif
