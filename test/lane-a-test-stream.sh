#!/usr/bin/env bash
# a-test-stream host tests — run from repo root (cc only).
if [ -z "${BASH_VERSION:-}" ]; then exec /usr/bin/env bash "$0" "$@"; fi
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_stream.c test/ar8030_record_validate_test.c \
  -o /tmp/ar8030_record_validate_test
timeout 60 /tmp/ar8030_record_validate_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_stream.c test/ar8030_stream_slices_test.c \
  -o /tmp/ar8030_stream_slices_test
timeout 60 /tmp/ar8030_stream_slices_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_stream.c test/ar8030_stream_edge_test.c \
  -o /tmp/ar8030_stream_edge_test
timeout 60 /tmp/ar8030_stream_edge_test
