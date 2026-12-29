/*
 * fpvos_thread_tsan_test.c — the USB reader thread against the control thread in fpvos_join_reader.c (the recorded ring and
 * the sample queue), under TSan or as a stress test: these two alone, as fast as they go. fpvos_join_threads_test.c has the whole of
 * fpvos_join.c with all its threads.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "fpvos_join_reader.h"

int main(void) {
    const unsigned stress = getenv("FPVOS_TSAN_STRESS") ? (unsigned)atoi(getenv("FPVOS_TSAN_STRESS")) : 1u;
    for (unsigned r = 0; r < stress; r++) assert(fpvos_join_reader_thread_test(40u) == 0);
    printf("fpvos_thread_tsan_test: OK\n");
    return 0;
}
