#!/usr/bin/env bash
# Lane a-test-enlarge: host tests for service/fpvos_enlarge.c (run from the repo root; needs bash, cc and timeout).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

RUN_TIMEOUT=(timeout 300)

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude \
  -fsanitize=undefined -fno-sanitize-recover=all \
  test/fpvos_enlarge_width_host_test.c -o /tmp/fpvos_enlarge_width_host_test
"${RUN_TIMEOUT[@]}" /tmp/fpvos_enlarge_width_host_test

# The two c2d tests include service/fpvos_enlarge.c themselves
cc -std=c11 -Wall -Wextra -Werror -O2 -rdynamic -Iinclude \
  test/fpvos_enlarge_c2d_host_test.c -ldl -o /tmp/fpvos_enlarge_c2d_host_test
"${RUN_TIMEOUT[@]}" /tmp/fpvos_enlarge_c2d_host_test

cc -std=c11 -Wall -Wextra -Werror -O2 -rdynamic -Iinclude \
  service/fpvos_enlarge.c test/fpvos_enlarge_open_missing_hal_test.c -ldl \
  -o /tmp/fpvos_enlarge_open_missing_hal_test
"${RUN_TIMEOUT[@]}" /tmp/fpvos_enlarge_open_missing_hal_test

cc -std=c11 -Wall -Wextra -Werror -O2 -rdynamic -Iinclude \
  service/fpvos_enlarge.c test/fpvos_enlarge_open_missing_device_open_test.c -ldl \
  -o /tmp/fpvos_enlarge_open_missing_device_open_test
"${RUN_TIMEOUT[@]}" /tmp/fpvos_enlarge_open_missing_device_open_test

cc -std=c11 -Wall -Wextra -Werror -O2 -rdynamic -Iinclude \
  service/fpvos_enlarge.c test/fpvos_enlarge_open_missing_create_test.c -ldl \
  -o /tmp/fpvos_enlarge_open_missing_create_test
"${RUN_TIMEOUT[@]}" /tmp/fpvos_enlarge_open_missing_create_test

cc -std=c11 -Wall -Wextra -Werror -O2 -rdynamic -Iinclude \
  -fsanitize=undefined -fno-sanitize-recover=all \
  test/fpvos_enlarge_c2d_edges_host_test.c -ldl \
  -o /tmp/fpvos_enlarge_c2d_edges_host_test
"${RUN_TIMEOUT[@]}" /tmp/fpvos_enlarge_c2d_edges_host_test