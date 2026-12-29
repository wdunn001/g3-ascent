#!/usr/bin/env bash
# Lane a-test-reply: host tests for service/fpvos_reply.c and the reply loop (run from repo root). Each is run as compiled for use and under
# ASan and UBSan, with a time limit.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
CC=(cc -std=c11 -Wall -Wextra -Werror -Iinclude -Itest/sitl)
CHECKED=(-g -O1 -no-pie -fsanitize=address,undefined -fno-sanitize-recover=undefined)
REPLY_LIBS=(service/fpvos_reply.c service/ar8030_ldpc.c service/ar8030_osd.c service/open8030_mac.c
  service/open8030_dev.c service/ar8030_tx.c service/ar8030_dsp_rx.c)

for name in codec link_types loop_exhaustive; do
  test="fpvos_reply_${name}_test"
  files=("${REPLY_LIBS[@]}" "test/$test.c")
  [ "$name" != link_types ] || files+=(test/sitl/phy_ul.c)
  "${CC[@]}" -O2 "${files[@]}" -lm -o "/tmp/$test"
  timeout -k 5 120 "/tmp/$test"
  "${CC[@]}" "${CHECKED[@]}" "${files[@]}" -lm -o "/tmp/${test}_checked"
  timeout -k 5 300 "/tmp/${test}_checked"
done
