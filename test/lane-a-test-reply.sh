#!/usr/bin/env bash
# Lane a-test-reply: host tests for service/fpvos_reply.c and reply loop (run from repo root).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
CC=(cc -std=c11 -Wall -Wextra -Werror -Iinclude)
REPLY_LIBS=(service/fpvos_reply.c service/ar8030_ldpc.c service/ar8030_osd.c service/open8030_mac.c
  service/open8030_dev.c service/ar8030_tx.c service/ar8030_dsp_rx.c)

"${CC[@]}" "${REPLY_LIBS[@]}" test/fpvos_reply_codec_test.c -lm -o /tmp/fpvos_reply_codec_test
/tmp/fpvos_reply_codec_test

"${CC[@]}" "${REPLY_LIBS[@]}" test/fpvos_reply_link_types_test.c -lm -o /tmp/fpvos_reply_link_types_test
/tmp/fpvos_reply_link_types_test

"${CC[@]}" "${REPLY_LIBS[@]}" test/fpvos_reply_loop_exhaustive_test.c -lm -o /tmp/fpvos_reply_loop_exhaustive_test
/tmp/fpvos_reply_loop_exhaustive_test