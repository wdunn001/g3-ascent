#!/usr/bin/env bash
# Lane a-test-mac: exhaustive host tests for service/open8030_mac.c (repo root; cc only).
# Not wired into test/host-tests.sh; run this script (or .try/run) for lane coverage.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude)
MAC=(service/open8030_mac.c)

cc "${CFLAGS[@]}" "${MAC[@]}" test/open8030_mac_crc_host_test.c -o /tmp/open8030_mac_crc_host_test
/tmp/open8030_mac_crc_host_test

cc "${CFLAGS[@]}" "${MAC[@]}" test/open8030_mac_wire_host_test.c -o /tmp/open8030_mac_wire_host_test
/tmp/open8030_mac_wire_host_test

cc "${CFLAGS[@]}" "${MAC[@]}" test/open8030_mac_ctrl_host_test.c -o /tmp/open8030_mac_ctrl_host_test
/tmp/open8030_mac_ctrl_host_test