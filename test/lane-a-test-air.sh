#!/usr/bin/env bash
# Lane a-test-air: host tests for include/fpvos_air.h (repo root, cc only).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  test/fpvos_air_host_model_test.c -o /tmp/fpvos_air_host_model_test
timeout 60 /tmp/fpvos_air_host_model_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  test/fpvos_air_host_levels_test.c -lm -o /tmp/fpvos_air_host_levels_test
timeout 60 /tmp/fpvos_air_host_levels_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  test/fpvos_air_host_clamp_test.c -o /tmp/fpvos_air_host_clamp_test
timeout 60 /tmp/fpvos_air_host_clamp_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  test/fpvos_air_host_power_test.c -o /tmp/fpvos_air_host_power_test
timeout 60 /tmp/fpvos_air_host_power_test
