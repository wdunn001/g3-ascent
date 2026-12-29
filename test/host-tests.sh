#!/usr/bin/env bash
# Host C unit tests (canonical list). CI runs this via .github/workflows/ci.yml.
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

TG="${TINKERGLASS:-$REPO_ROOT/tinkerglass}"
TG_SDK=(-I"$TG/device/sdk")

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/open8030_mac.c test/open8030_mac_test.c -o /tmp/open8030_mac_test
/tmp/open8030_mac_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  test/ar8030_codecs_test.c -o /tmp/ar8030_codecs_test
/tmp/ar8030_codecs_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/s2_loader.c service/ar8030_tx.c service/fpvos_rx.c \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c test/ar8030_dsp_rx_test.c \
  -lm -lpthread -o /tmp/ar8030_dsp_rx_test
/tmp/ar8030_dsp_rx_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/s2_loader.c service/ar8030_tx.c service/fpvos_rx.c \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c test/fpvos_tx_sched_test.c \
  -lm -lpthread -o /tmp/fpvos_tx_sched_test
/tmp/fpvos_tx_sched_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/fpvos_reply.c service/ar8030_ldpc.c service/ar8030_osd.c service/open8030_mac.c \
  service/open8030_dev.c service/ar8030_tx.c service/ar8030_dsp_rx.c test/fpvos_reply_test.c -lm -o /tmp/fpvos_reply_test
/tmp/fpvos_reply_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/fpvos_reply.c service/ar8030_ldpc.c service/ar8030_osd.c service/open8030_mac.c \
  service/open8030_dev.c service/ar8030_tx.c service/ar8030_dsp_rx.c test/fpvos_air_pwr_test.c -lm -o /tmp/fpvos_air_pwr_test
/tmp/fpvos_air_pwr_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
  service/fpvos_reply.c service/ar8030_ldpc.c service/ar8030_osd.c service/open8030_mac.c \
  service/open8030_dev.c service/ar8030_tx.c service/ar8030_dsp_rx.c test/fpvos_air_test.c -lm -o /tmp/fpvos_air_test
/tmp/fpvos_air_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/fpvos_reply.c service/ar8030_ldpc.c service/ar8030_osd.c service/open8030_mac.c \
  service/open8030_dev.c service/ar8030_tx.c service/ar8030_dsp_rx.c test/fpvos_air_set_test.c -lm -o /tmp/fpvos_air_set_test
/tmp/fpvos_air_set_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/s2_loader.c service/ar8030_tx.c service/fpvos_rx.c \
  service/ar8030_ldpc.c service/ar8030_stream.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c test/fpvos_video_fixes_test.c \
  -lm -lpthread -o /tmp/fpvos_video_fixes_test
/tmp/fpvos_video_fixes_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen -Ipreload \
  service/fpvos_osd_link.c service/ar8030_osd.c test/fpvos_osd_test.c -lpthread -o /tmp/fpvos_osd_test
/tmp/fpvos_osd_test
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude service/ar8030_rx_wide.c service/ar8030_ldpc.c \
  service/ar8030_dsp_rx.c test/ar8030_rx_wide_test.c -lm -o /tmp/ar8030_rx_wide_test
/tmp/ar8030_rx_wide_test
BURST="service/ar8030_burst.c service/ar8030_rx_wide.c service/ar8030_dsp_rx.c service/ar8030_ldpc.c test/ar8030_burst_test.c"
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude $BURST -lm -o /tmp/ar8030_burst_test
/tmp/ar8030_burst_test
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude -DFPVOS_BURST_LIB $BURST test/fpvos_wide_test.c -lm -o /tmp/fpvos_wide_test
/tmp/fpvos_wide_test
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude -Igen -DFPVOS_BURST_LIB $BURST test/fpvos_cp_mrc_test.c -lm -o /tmp/fpvos_cp_mrc_test
/tmp/fpvos_cp_mrc_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_again_test.c -o /tmp/fpvos_again_test
/tmp/fpvos_again_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_order_test.c -o /tmp/fpvos_order_test
/tmp/fpvos_order_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_rate_test.c -o /tmp/fpvos_rate_test
/tmp/fpvos_rate_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_latency_test.c -o /tmp/fpvos_latency_test
/tmp/fpvos_latency_test
cc -std=c11 -Wall -Wextra -Werror -O2 -rdynamic -Iinclude service/fpvos_enlarge.c test/fpvos_enlarge_test.c -ldl -o /tmp/fpvos_enlarge_test
/tmp/fpvos_enlarge_test
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude test/fpvos_panel_test.c -lm -o /tmp/fpvos_panel_test
/tmp/fpvos_panel_test
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude test/fpvos_lead_test.c -lm -o /tmp/fpvos_lead_test
/tmp/fpvos_lead_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_strips_gate_test.c -o /tmp/fpvos_strips_gate_test
/tmp/fpvos_strips_gate_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_sps_test.c -o /tmp/fpvos_sps_test
/tmp/fpvos_sps_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_video_test.c -o /tmp/fpvos_video_test
/tmp/fpvos_video_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen test/fpvos_unit_test.c -o /tmp/fpvos_unit_test
/tmp/fpvos_unit_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_width_test.c -o /tmp/fpvos_width_test
/tmp/fpvos_width_test
cc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude test/fpvos_combine_test.c -o /tmp/fpvos_combine_test -lm
/tmp/fpvos_combine_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_rx_gain_test.c -o /tmp/fpvos_rx_gain_test -lm
/tmp/fpvos_rx_gain_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_dsp_rx.c service/ar8030_tx.c service/ar8030_ldpc.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c test/fpvos_l1c_lite_test.c \
  -lm -o /tmp/fpvos_l1c_lite_test
/tmp/fpvos_l1c_lite_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_tx.c service/ar8030_dsp_rx.c service/ar8030_ldpc.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c service/s2_loader.c service/fpvos_tx_cal.c \
  test/fpvos_tx_pwr_test.c -lm -lpthread -o /tmp/fpvos_tx_pwr_test
/tmp/fpvos_tx_pwr_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen "${TG_SDK[@]}" \
  service/fpvos_session.c service/s2_loader.c test/fpvos_session_test.c -lm -lpthread -o /tmp/fpvos_session_test
/tmp/fpvos_session_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen "${TG_SDK[@]}" \
  service/fpvos_session.c test/fpvos_supervisor_test.c -o /tmp/fpvos_supervisor_test
timeout 60 /tmp/fpvos_supervisor_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen -Ipreload "${TG_SDK[@]}" \
  test/fpvos_aircraft_test.c -o /tmp/fpvos_aircraft_test
/tmp/fpvos_aircraft_test
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen -Ipreload "${TG_SDK[@]}" \
  test/fpvos_rec_test.c -o /tmp/fpvos_rec_test
/tmp/fpvos_rec_test

# Parsers of what comes over the air, fuzzed under ASan and UBSan
cc -std=c11 -g -O1 -no-pie -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iinclude \
  service/open8030_mac.c service/open8030_dev.c service/ar8030_osd.c service/ar8030_stream.c \
  service/ar8030_ldpc.c service/ar8030_tx.c service/ar8030_dsp_rx.c service/fpvos_reply.c \
  test/ota_fuzz.c -lm -o /tmp/ota_fuzz
timeout 600 /tmp/ota_fuzz
# Transmit limits
cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen \
  service/ar8030_tx.c service/ar8030_dsp_rx.c service/ar8030_ldpc.c service/ar8030_osd.c \
  service/open8030_mac.c service/open8030_dev.c service/s2_loader.c service/fpvos_tx_cal.c \
  test/fpvos_txlimits_test.c -lm -lpthread -o /tmp/fpvos_txlimits_test
/tmp/fpvos_txlimits_test
# The L1C program itself, with memory where its registers are: nothing is transmitted without live temperatures
cc -std=c11 -O1 -no-pie -fno-pie -Wall -Wextra -Werror -Iinclude -Igen test/fpvos_l1c_temps_test.c -o /tmp/fpvos_l1c_temps_test
timeout 60 /tmp/fpvos_l1c_temps_test
# The receiver on simulated air (test/sitl; the rest of it needs the air unit's sources): carriers off by 10 ppm, every width and rate, replies
cc -std=c11 -D_GNU_SOURCE -O2 -no-pie -fno-pie -Wall -Wextra -Werror -Iinclude -Igen -Itest/sitl \
  test/sitl/phy_test.c test/sitl/phy_dl.c test/sitl/phy_ul.c test/sitl/chan.c test/sitl/sim.c \
  service/fpvos_rx.c service/ar8030_stream.c service/ar8030_burst.c service/ar8030_rx_wide.c service/ar8030_dsp_rx.c \
  service/ar8030_ldpc.c service/fpvos_reply.c service/open8030_mac.c service/ar8030_osd.c service/open8030_dev.c \
  service/ar8030_tx.c -lm -o /tmp/sitl_phy_test
/tmp/sitl_phy_test
# Which bridge commands may be sent again
cc -std=c11 -Wall -Wextra -Werror -Iinclude test/fpvos_bridge_cmd_test.c -o /tmp/fpvos_bridge_cmd_test
/tmp/fpvos_bridge_cmd_test
# The bench kit's scripts, with stand-ins for adb, tg, ssh and docker
bash test/bench_scripts_test.sh
# Host tests of single modules
bash test/lane-a-test-mac.sh
bash test/lane-a-test-dev.sh
bash test/lane-a-test-ldpc.sh
bash test/lane-a-test-stream.sh
bash test/lane-a-test-osd.sh
bash test/lane-a-test-dsprx.sh
bash test/lane-a-test-wide.sh
bash test/lane-a-test-burst.sh
bash test/lane-a-test-reply.sh
bash test/lane-a-test-air.sh
# Join option and pair file parsers under ASan and UBSan
bash test/lane-a-fuzz-join.sh
# Error paths of the services, with injected failures
bash test/lane-a-leaks.sh
# The video record framer, fuzzed under ASan and UBSan
bash test/lane-a-fuzz-rec.sh
# Radio bridge answers and stream slots over a fake USB device
bash test/lane-a-fuzz-usb.sh
# The session: settings, data files and command line under ASan and UBSan
bash test/lane-a-fuzz-session.sh
# The join command with all its threads, the ring and sample queue between two of them, and the session's supervisor, under TSan
bash test/lane-a-tsan.sh
