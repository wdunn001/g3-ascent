#!/usr/bin/env bash
# Link with the paired air unit and show its video. TRANSMITS.
#   CHANNEL=15|23|24|25  SECONDS_RUN=20  REGION=auto  WIDTH= (empty: 5 MHz; e.g. auto:20)
. "$(dirname "$0")/lib.sh"
bench_start 06-link "$@"
no_args
channel=${CHANNEL:-15}
seconds=${SECONDS_RUN:-20}
region=${REGION:-auto}
width=${WIDTH:-}
case $channel in 15 | 23 | 24 | 25) ;; *) die "CHANNEL must be 15, 23, 24 or 25 to transmit, got '$channel'" ;; esac
case $width in '' | 5 | 10 | 20 | 40 | auto:10 | auto:20 | auto:40) ;; *) die "WIDTH must be 5, 10, 20, 40 or auto:10|20|40" ;; esac
need_region "$region"
need_number SECONDS_RUN "$seconds" 1 600
extra=()
[ -z "$width" ] || extra=("--width=$width")
will "require a passed audit and the pair file" \
  "ask three times, then TRANSMIT: 'fpvos_view join --live-tx' on channel $channel for $seconds s, region $region ${width:+width $width}"
need_goggles
need_mod
need_audit
[ "$DRY" = 1 ] || dev_true "test -s $DEV_ASSETS/pair" || die "not paired: run 05-pair.sh"
confirm_transmit "$region"
join_run --live-tx "--channel=$channel" "--seconds=$seconds" "--region=$region" "${extra[@]}"
[ "$DRY" = 1 ] && exit 0
logged "rhythm LOCKED" || die "FAIL: no air unit heard"
! logged "paired to another ground" || die "FAIL: the air unit is paired to another goggle: run 05-pair.sh"
say "the run ended. Fill in the checklist from these lines:"
grep -E "took us|join: video:|pictures received=|latency of the run|tx-safety final|stock O4 radio|missed cycles" "$LOG" || say "(none of the summary lines are there: see $LOG)"
