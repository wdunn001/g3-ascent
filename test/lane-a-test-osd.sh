#!/usr/bin/env bash
# lane/a-test-osd — host unit tests for service/ar8030_osd.c (run from repo root).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OSD=(service/ar8030_osd.c)
CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude)

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_crc_build_test.c -o /tmp/ar8030_osd_crc_build_test
/tmp/ar8030_osd_crc_build_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_type45_test.c -o /tmp/ar8030_osd_type45_test
/tmp/ar8030_osd_type45_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_info_test.c -o /tmp/ar8030_osd_info_test
/tmp/ar8030_osd_info_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_msp_test.c -o /tmp/ar8030_osd_msp_test
/tmp/ar8030_osd_msp_test

cc "${CFLAGS[@]}" "${OSD[@]}" test/ar8030_osd_scan_test.c -o /tmp/ar8030_osd_scan_test
/tmp/ar8030_osd_scan_test