#!/usr/bin/env bash
# Puts the run logs and the goggles' logs into one archive on this laptop. Read only on the goggles.
. "$(dirname "$0")/lib.sh"
bench_start 07-collect "$@"
no_args
will "copy the goggles' logs into $SESSION (read only; works without goggles for the laptop's logs)" \
  "pack $SESSION into $BENCH_HOME/g3-bench-logs-TIME.tar.gz; nothing is sent anywhere" \
  "the archive holds device serial numbers and radio addresses: keep it private"
if [ "$DRY" = 1 ]; then say "[dry-run] would run adb shell reads, tg logs --all --report, tar"; exit 0; fi
need_node
if command -v adb > /dev/null && goggles_present; then
  get() { adb shell "$2" < /dev/null > "$SESSION/$1" 2>&1 || say "could not get $1"; }
  get fpvos.log 'cat /data/tinkerglass/run/fpvos/fpvos.log'
  get tinkerglass.log 'cat /data/tinkerglass/log/tinkerglass.log'
  get dmesg.txt 'dmesg'
  get pair.txt "cat $DEV_ASSETS/pair"
  get versions.txt 'getprop ro.build.version.incremental; cat /proc/sys/kernel/random/boot_id'
  if [ -x "$TG" ]; then
    "$TG" status < /dev/null > "$SESSION/tg-status.txt" 2>&1 || say "tg status failed"
    "$TG" logs --all --report="$SESSION/tg-report.json" < /dev/null > /dev/null 2>&1 || say "tg logs failed"
  fi
else
  say "no goggles over ADB: packing the laptop's logs only"
fi
[ -f "$KIT/VERSIONS" ] && cp "$KIT/VERSIONS" "$KIT/SHA256SUMS" "$SESSION/"
archive=$BENCH_HOME/g3-bench-logs-$(date +%Y%m%d-%H%M%S).tar.gz
tar -czf "$archive" -C "$BENCH_HOME" session
say "archive: $archive"
