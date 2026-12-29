#!/usr/bin/env bash
# Does anything measure the radio's temperatures while the mod's radio programs run? Transmits nothing.
#   SECONDS_RUN=60
. "$(dirname "$0")/lib.sh"
bench_start 09-temps "$@"
no_args
seconds=${SECONDS_RUN:-60}
need_number SECONDS_RUN "$seconds" 1 600
will "ask, then run 'fpvos_view tx-safe temps' on the goggles for $seconds s" \
  "which loads the mod's radio firmware into RAM, tunes to nothing and sends no transmit command," \
  "sets the temperatures that DJI's programs left in the radio's memory to 0 and looks whether they come back," \
  "and puts DJI's radio firmware back"
need_goggles
need_mod
confirm "Look at the temperatures? (O4 video stops while it runs; do not arm an O4 aircraft)" || die "not confirmed"
run adb shell "$DEV_BIN tx-safe temps --seconds=$seconds 2>&1" || true
[ "$DRY" = 1 ] && exit 0
if logged "NOT MEASURED"; then say "result: nobody measures them. The transmitter has to stay off."
elif logged "WRITTEN"; then say "result: something writes them. Send the log: this was not expected."
else die "no result: see $LOG"; fi
