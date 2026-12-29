#!/usr/bin/env bash
# lane/a-test-osd — host unit tests for service/ar8030_osd.c (run from repo root).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OSD=(service/ar8030_osd.c)
# With ASan and UBSan: a test that reads past its own buffer fails too.
CFLAGS=(-std=c11 -g -O1 -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iinclude)

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_crc_build_test.c -o /tmp/ar8030_osd_crc_build_test
timeout 60 /tmp/ar8030_osd_crc_build_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_type45_test.c -o /tmp/ar8030_osd_type45_test
timeout 60 /tmp/ar8030_osd_type45_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_info_test.c -o /tmp/ar8030_osd_info_test
timeout 60 /tmp/ar8030_osd_info_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_msp_test.c -o /tmp/ar8030_osd_msp_test
timeout 60 /tmp/ar8030_osd_msp_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_scan_test.c -o /tmp/ar8030_osd_scan_test
timeout 60 /tmp/ar8030_osd_scan_test
