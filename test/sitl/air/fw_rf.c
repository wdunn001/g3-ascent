/* Open8030's radio driver as it is, and a look at one of its private numbers. SPDX-License-Identifier: AGPL-3.0-or-later */
#include "src/rf_device.c"
int sitl_ap_dbm(void);
int sitl_ap_dbm(void) { return power_level[8]; }
