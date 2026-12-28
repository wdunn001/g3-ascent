#!/usr/bin/env bash
# Lane verification for tools/test.sh (run from repo root on the lab host).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

grep -q 'bash test/host-tests.sh' .github/workflows/ci.yml

# Full aggregator: host tests via test/host-tests.sh plus dsp/ceva checks and selftests.
bash tools/test.sh
