#!/usr/bin/env bash
# lane/a-test-dsprx - host tests for service/ar8030_dsp_rx.c (cc + python3 only).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

RX="service/ar8030_dsp_rx.c"
LDPC="service/ar8030_ldpc.c"
SRC=("$RX" "$LDPC")
CFLAGS=(-std=c11 -Wall -Wextra -Werror -Iinclude)

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_guards_test.c -lm -o /tmp/ar8030_dsp_rx_guards_test
/tmp/ar8030_dsp_rx_guards_test

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_resampler_nco_test.c -lm -o /tmp/ar8030_dsp_rx_resampler_nco_test
/tmp/ar8030_dsp_rx_resampler_nco_test

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_fft_sync_test.c -lm -o /tmp/ar8030_dsp_rx_fft_sync_test
/tmp/ar8030_dsp_rx_fft_sync_test

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_slot_chain_test.c -lm -o /tmp/ar8030_dsp_rx_slot_chain_test
/tmp/ar8030_dsp_rx_slot_chain_test

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_pilot_wide_test.c -lm -o /tmp/ar8030_dsp_rx_pilot_wide_test
/tmp/ar8030_dsp_rx_pilot_wide_test

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_words_test.c -lm -o /tmp/ar8030_dsp_rx_words_test
/tmp/ar8030_dsp_rx_words_test

cc "${CFLAGS[@]}" "${SRC[@]}" test/ar8030_dsp_rx_ddc_mrc_test.c -lm -o /tmp/ar8030_dsp_rx_ddc_mrc_test
/tmp/ar8030_dsp_rx_ddc_mrc_test

python3 test/ar8030_dsp_rx_pilot_ref.py

cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/s2_loader.c service/ar8030_tx.c service/fpvos_rx.c \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c test/ar8030_dsp_rx_test.c \
  -lm -lpthread -o /tmp/ar8030_dsp_rx_test
/tmp/ar8030_dsp_rx_test