#!/usr/bin/env bash
# Run all host tests (same list as CI) plus dsp/ceva --check and simulator selftests.
# SPDX-License-Identifier: AGPL-3.0-or-later
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

HOST_TESTS="$ROOT/test/host-tests.sh"
if [[ ! -f "$HOST_TESTS" ]]; then
  echo "missing canonical host test script: $HOST_TESTS" >&2
  echo "CI should delegate to test/host-tests.sh; restore it from .github/workflows/ci.yml" >&2
  exit 2
fi

declare -a NAMES=()
declare -a STATUS=()
passes=0
fails=0

run_suite() {
  local name="$1"
  shift
  NAMES+=("$name")
  local log
  log="$(mktemp)"
  if "$@" >"$log" 2>&1; then
    STATUS+=("PASS")
  else
    STATUS+=("FAIL")
    cat "$log" >&2
  fi
  rm -f "$log"
  case "${STATUS[-1]}" in
    PASS) passes=$((passes + 1)) ;;
    FAIL) fails=$((fails + 1)) ;;
  esac
}

run_suite "host C unit tests (test/host-tests.sh)" bash "$HOST_TESTS"
run_suite "ceva_asm selftest" python3 "$ROOT/dsp/ceva/sdk/ceva_asm.py" selftest
run_suite "ceva_sim selftest" python3 "$ROOT/dsp/ceva/sdk/ceva_sim.py" selftest
run_suite "build_fpvos_dsp.py --check" python3 "$ROOT/dsp/ceva/build_fpvos_dsp.py" --check
run_suite "build_fpvos_burst.py --check" python3 "$ROOT/dsp/ceva/build_fpvos_burst.py" --check

echo "=== tools/test.sh summary ==="
for i in "${!NAMES[@]}"; do
  printf "  %s  %s\n" "${STATUS[$i]}" "${NAMES[$i]}"
done
echo "passed: $passes  failed: $fails"
if (( fails > 0 )); then
  exit 1
fi
exit 0
