#!/usr/bin/env bash
# Host tests for ar8030_rx_wide.c: run from repo root (cc only). The receiver runs under ASan and UBSan.
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

WIDE="service/ar8030_rx_wide.c service/ar8030_ldpc.c service/ar8030_dsp_rx.c"
SAN="-g -no-pie -fsanitize=address,undefined -fno-sanitize-recover=undefined"

cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude $WIDE test/ar8030_rx_wide_static_test.c -lm -o /tmp/ar8030_rx_wide_static_test
timeout 120 /tmp/ar8030_rx_wide_static_test

cc -std=c11 -Wall -Wextra -Werror -O2 $SAN -Iinclude $WIDE test/ar8030_rx_wide_receive_test.c -lm -o /tmp/ar8030_rx_wide_receive_test
timeout 600 /tmp/ar8030_rx_wide_receive_test
