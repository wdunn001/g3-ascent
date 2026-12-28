#!/usr/bin/env bash
# lane/cur-robust host tests — run from repo root (cc only).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TG_SDK="${TINKERGLASS:-./tinkerglass}/device/sdk"
if [[ ! -f "${TG_SDK}/tg_contract.h" ]]; then
    echo "lane-robust: missing ${TG_SDK}/tg_contract.h (checkout tinkerglass at ./tinkerglass or set TINKERGLASS)" >&2
    exit 1
fi

cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_bridge_cmd_test.c -o /tmp/fpvos_bridge_cmd_test
/tmp/fpvos_bridge_cmd_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen -I"${TG_SDK}" \
  service/fpvos_session.c service/s2_loader.c test/fpvos_session_test.c -lm -lpthread -o /tmp/fpvos_session_test
/tmp/fpvos_session_test
