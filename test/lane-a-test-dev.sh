#!/usr/bin/env bash
# Lane a-test-dev: exhaustive open8030_dev host tests (run from repo root).
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude)
# open8030_dev.o always references ar8030_build_air_cmd and ar8030_ul_build_dev_frame.
DEV_OBJ=(service/open8030_dev.c service/open8030_mac.c)
# ar8030_ul_synth_to_15m36 in ar8030_tx.c uses resampler/NCO/synth from ar8030_dsp_rx.c.
DEV_DEPS=(service/ar8030_ldpc.c service/ar8030_osd.c service/ar8030_tx.c service/ar8030_dsp_rx.c -lm)

cc "${CFLAGS[@]}" "${DEV_OBJ[@]}" "${DEV_DEPS[@]}" \
  test/open8030_dev_ap_ext_test.c -o /tmp/open8030_dev_ap_ext_test
/tmp/open8030_dev_ap_ext_test

cc "${CFLAGS[@]}" "${DEV_OBJ[@]}" "${DEV_DEPS[@]}" \
  test/open8030_dev_fsm_test.c -o /tmp/open8030_dev_fsm_test
/tmp/open8030_dev_fsm_test

cc "${CFLAGS[@]}" "${DEV_OBJ[@]}" "${DEV_DEPS[@]}" \
  test/open8030_dev_io_test.c -o /tmp/open8030_dev_io_test
/tmp/open8030_dev_io_test