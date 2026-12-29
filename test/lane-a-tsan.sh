#!/usr/bin/env bash
# lane/q-a-tsan: thread safety, under the thread sanitizer (repo root): the whole of cmd_join() with its reader, receiver, decoder and control
# threads, the ring and the sample queue between the reader and the control thread by themselves, and the session's supervisor.
# Where the sanitizer cannot run, the same programs run several times without it.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TG_SDK="${TINKERGLASS:-./tinkerglass}/device/sdk"
if [[ ! -f "${TG_SDK}/tg_contract.h" ]]; then
  echo "lane-a-tsan: missing ${TG_SDK}/tg_contract.h (set TINKERGLASS)" >&2
  exit 1
fi

OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
export TMPDIR="$OUT"
INC=(-std=c11 -Iinclude -Igen -I"${TG_SDK}")
WARN=(-Wall -Wextra -Werror)

# It is of use only if it finds a race that is there. Some kernels' address layout is too random for it: once more without
cat >"$OUT/probe.c" <<'PROBE'
#include <pthread.h>
static int g;
static void *add(void *a) { for (int i = 0; i < 100000; i++) g++; return a; }
int main(void) {
    pthread_t t[2];
    for (int i = 0; i < 2; i++) if (pthread_create(&t[i], 0, add, 0)) return 1;
    for (int i = 0; i < 2; i++) pthread_join(t[i], 0);
    return 0;
}
PROBE
RUN=()
finds_race() {
  local rc=0
  timeout 60 "$@" "$OUT/probe" >"$OUT/probe.log" 2>&1 || rc=$?
  [[ $rc -eq 66 ]] && grep -q 'ThreadSanitizer: data race' "$OUT/probe.log"
}
export TSAN_OPTIONS="exitcode=66"
SAN=()
TIMES=4
if cc -fsanitize=thread -g -O1 "$OUT/probe.c" -o "$OUT/probe" -lpthread >"$OUT/probe.log" 2>&1; then
  if finds_race; then
    SAN=(-fsanitize=thread) TIMES=1
  elif finds_race setarch -R; then
    SAN=(-fsanitize=thread) TIMES=1 RUN=(setarch -R)
  fi
fi
if [[ ${#SAN[@]} -eq 0 ]]; then
  echo "lane-a-tsan: the thread sanitizer does not work here, running without it, $TIMES times each:"
  tail -n 3 "$OUT/probe.log" || true
fi

# run SECONDS PROGRAM...: each of TIMES runs has that long
run() {
  local most=$1; shift
  for ((i = 0; i < TIMES; i++)); do timeout -k 10 "$most" ${RUN[@]+"${RUN[@]}"} "$@"; done
}

BUILD=(-g -O1 ${SAN[@]+"${SAN[@]}"})

cc "${INC[@]}" "${WARN[@]}" "${BUILD[@]}" -DFPVOS_JOIN_READER_THREAD_TEST \
  service/fpvos_join_reader.c test/fpvos_thread_tsan_test.c -lm -lpthread -o "$OUT/reader"
FPVOS_TSAN_STRESS=3 run 120 "$OUT/reader"

cc "${INC[@]}" "${WARN[@]}" "${BUILD[@]}" service/fpvos_session.c test/fpvos_supervisor_test.c -o "$OUT/supervisor"
run 180 "$OUT/supervisor"

# The join command. Not for the sanitizer: the simulator's transmitter and channel, which one thread alone uses and which take the most time.
PIDS=()
part() { local o=$1; shift; cc "${INC[@]}" "${WARN[@]}" -D_GNU_SOURCE "$@" -o "$OUT/$o.o" & PIDS+=($!); }
for f in phy_dl chan; do part "sitl_$f" -g -O3 -Itest/sitl -c "test/sitl/$f.c"; done
part join "${BUILD[@]}" -D__ANDROID__=1 -c service/fpvos_join.c
for f in fpvos_join_parse fpvos_join_reader fpvos_rx fpvos_session fpvos_osd_link fpvos_reply s2_loader ar8030_burst ar8030_rx_wide \
         ar8030_dsp_rx ar8030_ldpc ar8030_stream ar8030_osd ar8030_tx open8030_mac open8030_dev; do
  part "$f" "${BUILD[@]}" -c "service/$f.c"
done
for p in "${PIDS[@]}"; do wait "$p"; done
WRAP=()
for f in radio_load_volatile radio_stock bridge_tune_5g bridge_dsp_maps bridge_burst_sym0 bridge_tx_stage_at bridge_tx_info bridge_sched_config \
         bridge_sched_ready bridge_sched_start bridge_sched_stop bridge_stream_fiq_cb bridge_stream_duplex; do
  WRAP+=("-Wl,--wrap=s2_$f")
done
cc "${INC[@]}" -Itest/sitl "${WARN[@]}" "${BUILD[@]}" "${WRAP[@]}" test/fpvos_join_threads_test.c "$OUT"/*.o -lm -lpthread -o "$OUT/join"
run 300 "$OUT/join"

if [[ ${#SAN[@]} -gt 0 ]]; then echo "lane-a-tsan: thread sanitizer run OK"; else echo "lane-a-tsan: stress run OK (without the sanitizer)"; fi
