/* The little of Zephyr that Open8030's main.c asks for, for the loop's build. SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once
#include <errno.h>
#include <stdint.h>
extern void sitl_air_idle(void);
static inline void arch_nop(void) { sitl_air_idle(); }
static inline unsigned arch_irq_lock(void) { return 0; }
