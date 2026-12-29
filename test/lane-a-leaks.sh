#!/usr/bin/env bash
# lane/q-a-leaks — service error-path resource leak tests (run from repo root).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TG_SDK="${TINKERGLASS:-./tinkerglass}/device/sdk"
if [[ ! -f "${TG_SDK}/tg_contract.h" ]]; then
    echo "lane-a-leaks: missing ${TG_SDK}/tg_contract.h (set TINKERGLASS)" >&2
    exit 1
fi

cc -std=c11 -Wall -Wextra -Werror -rdynamic -Iinclude -Igen -I"${TG_SDK}" \
  -Wl,--wrap=socket -Wl,--wrap=fork -Wl,--wrap=fsync -Wl,--wrap=rename \
  -Wl,--wrap=pthread_mutex_init -Wl,--wrap=pthread_mutex_destroy -Wl,--wrap=pthread_mutex_lock \
  service/fpvos_osd_link.c service/panel_out.c service/fpvos_enlarge.c \
  service/fpvos_session.c service/s2_loader.c test/service_leak_test.c \
  -ldl -lm -lpthread -o /tmp/service_leak_test
/tmp/service_leak_test