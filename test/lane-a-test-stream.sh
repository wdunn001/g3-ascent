#!/usr/bin/env bash
# lane/q-a-test-stream host tests — run from repo root (cc only).
if [ -z "${BASH_VERSION:-}" ]; then exec /usr/bin/env bash "$0" "$@"; fi
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_stream.c test/ar8030_record_validate_test.c \
  -o /tmp/ar8030_record_validate_test
/tmp/ar8030_record_validate_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_stream.c test/ar8030_stream_slices_test.c \
  -o /tmp/ar8030_stream_slices_test
/tmp/ar8030_stream_slices_test

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  test/ar8030_codecs_test.c -o /tmp/ar8030_codecs_test
/tmp/ar8030_codecs_test