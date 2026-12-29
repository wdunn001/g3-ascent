#!/usr/bin/env bash
# lane/a-test-ldpc host tests — run from repo root (cc only).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

cc -std=c11 -O2 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_ldpc.c \
  test/ar8030_ldpc_ref.c \
  test/ar8030_ldpc_host_test.c \
  -o /tmp/ar8030_ldpc_host_test
timeout 120 /tmp/ar8030_ldpc_host_test
