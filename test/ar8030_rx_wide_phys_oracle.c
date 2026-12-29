/*
 * Host PHY oracle entry for Python: independent ar8030_tones_wide() checks in C.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_rx_wide_tones_indep.h"

#include <stdio.h>

int main(void) {
    ar8030_test_tones_independent();
    puts("ar8030_rx_wide_phys_oracle: ok");
    return 0;
}