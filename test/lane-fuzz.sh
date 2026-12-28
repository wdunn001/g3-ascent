#!/usr/bin/env bash
# lane/cur-fuzz: fuzz the parsers of what comes over the air under ASan and UBSan. Run from the repo root (cc only).
set -euo pipefail
cd "$(dirname "$0")/.."

cc -std=c11 -g -O1 -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iinclude \
  service/open8030_mac.c service/open8030_dev.c service/ar8030_osd.c service/ar8030_stream.c \
  service/ar8030_ldpc.c service/ar8030_tx.c service/ar8030_dsp_rx.c service/fpvos_reply.c \
  test/ota_fuzz.c -lm -o /tmp/ota_fuzz
/tmp/ota_fuzz
