#!/usr/bin/env bash
# lane/q-a-test-session host tests for service/fpvos_session.c — run from repo root.
if [ -z "${BASH_VERSION:-}" ]; then exec /usr/bin/env bash "$0" "$@"; fi
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TG="${TINKERGLASS:-$ROOT/tinkerglass}"
TG_SDK=(-I"$TG/device/sdk")
CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude -Igen "${TG_SDK[@]}")

cc "${CFLAGS[@]}" test/fpvos_session_policy_exhaustive_test.c -o /tmp/fpvos_session_policy_exhaustive_test
timeout 120 /tmp/fpvos_session_policy_exhaustive_test

cc "${CFLAGS[@]}" service/fpvos_session.c test/fpvos_session_claim_host_test.c -o /tmp/fpvos_session_claim_host_test
timeout 120 /tmp/fpvos_session_claim_host_test

cc "${CFLAGS[@]}" service/fpvos_session.c test/fpvos_session_cmd_exhaustive_test.c -o /tmp/fpvos_session_cmd_exhaustive_test
timeout 180 /tmp/fpvos_session_cmd_exhaustive_test