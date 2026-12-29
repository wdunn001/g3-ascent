#!/usr/bin/env bash
# lane/q-a-fuzz-session: session command line and state-file fuzz under ASan/UBSan. Run from repo root.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TG_SDK="${TINKERGLASS:-./tinkerglass}/device/sdk"
if [[ ! -f "${TG_SDK}/tg_contract.h" ]]; then
    echo "lane-a-fuzz-session: missing ${TG_SDK}/tg_contract.h (set TINKERGLASS)" >&2
    exit 1
fi

cc -std=c11 -g -O1 -DFPVOS_SESSION_FUZZ -no-pie -Wall -Wextra -Werror \
  -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Iinclude -Igen -I"${TG_SDK}" \
  service/fpvos_session.c service/s2_loader.c test/session_fuzz.c -lm -lpthread -o /tmp/session_fuzz
timeout 600 /tmp/session_fuzz
