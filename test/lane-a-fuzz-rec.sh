#!/usr/bin/env bash
# lane/q-a-fuzz-rec: fuzz mov_write (recorder container writer) under ASan and UBSan. Run from the repo root.
set -euo pipefail
cd "$(dirname "$0")/.."

cc -std=c11 -g -O1 -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iinclude \
  service/mov_write.c test/rec_fuzz.c -o /tmp/rec_fuzz
timeout 600 /tmp/rec_fuzz