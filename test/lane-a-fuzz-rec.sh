#!/usr/bin/env bash
# lane/q-a-fuzz-rec: fuzz ar8030_stream 0x80 H.265 records (what the mod uses before decode/display/recording).
set -euo pipefail
cd "$(dirname "$0")/.."

cc -std=c11 -g -O1 -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iinclude \
  service/ar8030_stream.c test/rec_fuzz.c -o /tmp/rec_fuzz
timeout 600 /tmp/rec_fuzz
