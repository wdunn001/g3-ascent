#!/usr/bin/env bash
# lane/q-a-test-wide host tests for ar8030_rx_wide.c — run from repo root (cc, python3+numpy only).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

WIDE="service/ar8030_rx_wide.c service/ar8030_ldpc.c service/ar8030_dsp_rx.c"
INDEP="test/ar8030_rx_wide_tones_indep.c"

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude $WIDE $INDEP test/ar8030_rx_wide_static_test.c -lm -o /tmp/ar8030_rx_wide_static_test
/tmp/ar8030_rx_wide_static_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude $WIDE $INDEP test/ar8030_rx_wide_receive_test.c -lm -o /tmp/ar8030_rx_wide_receive_test
/tmp/ar8030_rx_wide_receive_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude $WIDE $INDEP test/ar8030_rx_wide_phys_oracle.c -lm -o /tmp/ar8030_rx_wide_phys_oracle
/tmp/ar8030_rx_wide_phys_oracle

python3 test/ar8030_rx_wide_oracle.py