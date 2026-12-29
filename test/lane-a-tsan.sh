#!/usr/bin/env bash
# lane/q-a-tsan: thread safety for the USB reader, session control, and supervisor (repo root; cc and python3 only).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TG_SDK="${TINKERGLASS:-./tinkerglass}/device/sdk"
if [[ ! -f "${TG_SDK}/tg_contract.h" ]]; then
  echo "lane-a-tsan: missing ${TG_SDK}/tg_contract.h (set TINKERGLASS)" >&2
  exit 1
fi

SRC=(
  -std=c11 -Wall -Wextra -Werror -Iinclude -Igen -I"${TG_SDK}"
  -DFPVOS_JOIN_READER_THREAD_TEST -DFPVOS_SESSION_THREAD_TEST
  service/fpvos_join_reader.c
  service/fpvos_session.c
  test/fpvos_thread_tsan_test.c
  -lm -lpthread
)

tsan_usable() {
  cat >/tmp/fpvos_tsan_probe.c <<'EOF'
int main(void) { return 0; }
EOF
  cc -fsanitize=thread -g -O1 /tmp/fpvos_tsan_probe.c -o /tmp/fpvos_tsan_probe >/dev/null 2>&1 || return 1
  /tmp/fpvos_tsan_probe >/dev/null 2>&1
}

JOIN_SYNTAX=(
  -std=c11 -Wall -Wextra -Werror -fsyntax-only
  -Iinclude -Igen -I"${TG_SDK}" -D__ANDROID__
  service/fpvos_join.c
)
cc "${JOIN_SYNTAX[@]}"

if tsan_usable; then
  cc "${SRC[@]}" -fsanitize=thread -g -O1 -o /tmp/fpvos_thread_tsan_test
  /tmp/fpvos_thread_tsan_test
  echo "lane-a-tsan: thread sanitizer run OK"
else
  echo "lane-a-tsan: TSan unavailable, stress loop"
  cc "${SRC[@]}" -pthread -o /tmp/fpvos_thread_tsan_test
  export FPVOS_TSAN_MS=2000
  export FPVOS_TSAN_STRESS=12
  /tmp/fpvos_thread_tsan_test
fi
