#!/usr/bin/env bash
# a-test-dsprx: host tests for service/ar8030_dsp_rx.c (cc only). Each is run as compiled for use and under ASan and UBSan, with a time limit.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

SRC=(service/ar8030_dsp_rx.c service/ar8030_ldpc.c)
CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude)
CHECKED=(-g -O1 -no-pie -fsanitize=address,undefined -fno-sanitize-recover=undefined)

for name in guards resampler_nco fft_sync slot_chain words ddc_mrc pilots soft; do
  test="ar8030_dsp_rx_${name}_test"
  cc "${CFLAGS[@]}" -O2 "${SRC[@]}" "test/$test.c" -lm -o "/tmp/$test"
  timeout -k 5 120 "/tmp/$test"
  cc "${CFLAGS[@]}" "${CHECKED[@]}" "${SRC[@]}" "test/$test.c" -lm -o "/tmp/${test}_checked"
  timeout -k 5 120 "/tmp/${test}_checked"
done
