#!/usr/bin/env bash
# Lane a-test-dev: exhaustive open8030_dev host tests (run from repo root).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude)
DEV_OBJ=(service/open8030_dev.c service/open8030_mac.c)

cc "${CFLAGS[@]}" "${DEV_OBJ[@]}" test/open8030_dev_ap_ext_test.c -o /tmp/open8030_dev_ap_ext_test
/tmp/open8030_dev_ap_ext_test

cc "${CFLAGS[@]}" "${DEV_OBJ[@]}" service/ar8030_osd.c \
  test/open8030_dev_fsm_test.c -o /tmp/open8030_dev_fsm_test
/tmp/open8030_dev_fsm_test

cc "${CFLAGS[@]}" "${DEV_OBJ[@]}" service/ar8030_osd.c \
  test/open8030_dev_io_test.c -o /tmp/open8030_dev_io_test
/tmp/open8030_dev_io_test