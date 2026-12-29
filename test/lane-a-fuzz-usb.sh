#!/usr/bin/env bash
# lane/q-a-fuzz-usb — USB bridge response fuzz under ASan/UBSan (run from repo root).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CFLAGS_W=( -std=c11 -Wall -Wextra -Werror -Iinclude -Igen )
SAN=( -g -O1 -no-pie -fsanitize=address,undefined -fno-sanitize-recover=undefined )

cc "${CFLAGS_W[@]}" service/s2_loader.c test/s2_loader_slot_wire_test.c -o /tmp/s2_loader_slot_wire_test
timeout 60 /tmp/s2_loader_slot_wire_test

cc "${SAN[@]}" "${CFLAGS_W[@]}" -D_DEFAULT_SOURCE \
  -Itest/shim -Itest/sitl/gog/shim \
  -include test/sitl/gog/shim/sys/system_properties.h \
  test/s2_usb_fuzz.c -o /tmp/s2_usb_fuzz
timeout 600 /tmp/s2_usb_fuzz
