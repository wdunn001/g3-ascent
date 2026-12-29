#!/usr/bin/env bash
<<<<<<< HEAD
# lane/q-a-test-burst — host tests for service/ar8030_burst.c (run from repo root).
=======
# a-test-burst: host tests for service/ar8030_burst.c (run from repo root).
>>>>>>> origin/main
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

BURST_LIBS="service/ar8030_burst.c service/ar8030_rx_wide.c service/ar8030_dsp_rx.c service/ar8030_ldpc.c"
BURST_TEST_SRC="test/ar8030_burst_test.c"

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS test/ar8030_burst_api_test.c -lm -o /tmp/ar8030_burst_api_test
/tmp/ar8030_burst_api_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS $BURST_TEST_SRC -DFPVOS_BURST_LIB \
  test/ar8030_burst_track_test.c -lm -o /tmp/ar8030_burst_track_test
/tmp/ar8030_burst_track_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS $BURST_TEST_SRC -DFPVOS_BURST_LIB \
  test/ar8030_burst_loss_regress_test.c -lm -o /tmp/ar8030_burst_loss_regress_test
/tmp/ar8030_burst_loss_regress_test
<<<<<<< HEAD

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS $BURST_TEST_SRC -DFPVOS_BURST_LIB \
  test/ar8030_burst_symbol_eq_test.c -lm -o /tmp/ar8030_burst_symbol_eq_test
/tmp/ar8030_burst_symbol_eq_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS $BURST_TEST_SRC -DFPVOS_BURST_LIB \
  test/ar8030_burst_symbol_paths_test.c -lm -o /tmp/ar8030_burst_symbol_paths_test
/tmp/ar8030_burst_symbol_paths_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS $BURST_TEST_SRC -DFPVOS_BURST_LIB \
  test/ar8030_burst_tracking_exhaustive_test.c -lm -o /tmp/ar8030_burst_tracking_exhaustive_test
/tmp/ar8030_burst_tracking_exhaustive_test

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  $BURST_LIBS $BURST_TEST_SRC -DFPVOS_BURST_LIB \
  test/ar8030_burst_decode_budget_test.c -lm -o /tmp/ar8030_burst_decode_budget_test
/tmp/ar8030_burst_decode_budget_test

python3 test/ar8030_burst_header_check.py
=======
>>>>>>> origin/main
