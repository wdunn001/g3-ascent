#!/usr/bin/env bash
# Lane cur-txlimits: compile and run transmit safety limit host tests (repo root, cc only).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_tx.c service/ar8030_dsp_rx.c service/ar8030_ldpc.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c service/s2_loader.c service/fpvos_tx_cal.c \
  test/fpvos_txlimits_test.c -lm -lpthread -o /tmp/fpvos_txlimits_test
/tmp/fpvos_txlimits_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_tx.c service/ar8030_dsp_rx.c service/ar8030_ldpc.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c service/s2_loader.c service/fpvos_tx_cal.c \
  test/fpvos_tx_pwr_test.c -lm -lpthread -o /tmp/fpvos_tx_pwr_test
/tmp/fpvos_tx_pwr_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/s2_loader.c service/ar8030_tx.c service/fpvos_rx.c \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c \
  test/fpvos_tx_sched_test.c -lm -lpthread -o /tmp/fpvos_tx_sched_test
/tmp/fpvos_tx_sched_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/ar8030_tx.c service/ar8030_ldpc.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c test/fpvos_l1c_lite_test.c \
  -lm -o /tmp/fpvos_l1c_lite_test
/tmp/fpvos_l1c_lite_test