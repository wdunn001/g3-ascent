#!/usr/bin/env bash
# lane/q-a-fuzz-join: join option and pair-file parsers under ASan/UBSan. Run from repo root (cc only).
if [ -z "${BASH_VERSION:-}" ]; then exec /usr/bin/env bash "$0" "$@"; fi
set -euo pipefail
cd "$(dirname "$0")/.."

DEPS=(
  service/fpvos_join_parse.c
  service/fpvos_tx_cal.c
  service/s2_loader.c
  service/ar8030_tx.c
  service/ar8030_dsp_rx.c
  service/ar8030_ldpc.c
  service/ar8030_osd.c
  service/open8030_mac.c
  service/open8030_dev.c
)

cc -std=c11 -g -O1 -no-pie -Wall -Wextra -Werror \
  -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Iinclude -Igen -DFPVOS_JOIN_PARSE_COUNTERS \
  "${DEPS[@]}" test/join_fuzz.c -lm -lpthread -o /tmp/join_fuzz
timeout 600 /tmp/join_fuzz