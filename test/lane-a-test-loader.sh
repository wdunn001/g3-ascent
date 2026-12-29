#!/usr/bin/env bash
# Host tests for service/s2_loader.c (run from repo root).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude -Igen)
ANDROID_CFLAGS=(-D_DEFAULT_SOURCE -Itest/android_stubs)

cc "${CFLAGS[@]}" service/s2_loader.c test/s2_loader_slot_wire_test.c -o /tmp/s2_loader_slot_wire_test
timeout 90 /tmp/s2_loader_slot_wire_test

cc "${CFLAGS[@]}" "${ANDROID_CFLAGS[@]}" test/s2_loader_host_test.c -o /tmp/s2_loader_host_test
timeout 240 /tmp/s2_loader_host_test

cc "${CFLAGS[@]}" "${ANDROID_CFLAGS[@]}" test/s2_loader_bridge_pay_test.c -o /tmp/s2_loader_bridge_pay_test
timeout 150 /tmp/s2_loader_bridge_pay_test

cc "${CFLAGS[@]}" "${ANDROID_CFLAGS[@]}" test/s2_loader_bridge_xfer_test.c -o /tmp/s2_loader_bridge_xfer_test
timeout 150 /tmp/s2_loader_bridge_xfer_test

cc "${CFLAGS[@]}" "${ANDROID_CFLAGS[@]}" test/s2_loader_stream_urb_test.c -o /tmp/s2_loader_stream_urb_test
timeout 180 /tmp/s2_loader_stream_urb_test

# The whole load, with every device operation failing once
cc "${CFLAGS[@]}" "${ANDROID_CFLAGS[@]}" test/s2_loader_load_test.c -o /tmp/s2_loader_load_test
timeout 180 /tmp/s2_loader_load_test
