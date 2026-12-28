#!/usr/bin/env bash
# Pair with the air unit on CH 15. TRANSMITS.
#   REGION=auto|ce|fcc|0..14  SECONDS_RUN=60
. "$(dirname "$0")/lib.sh"
bench_start 05-pair "$@"
no_args
region=${REGION:-auto}
seconds=${SECONDS_RUN:-60}
need_region "$region"
need_number SECONDS_RUN "$seconds" 10 600
will "require a passed audit (03-audit.sh)" \
  "ask three times, then TRANSMIT: 'fpvos_view join --live-tx --bind' on CH 15 (5839 MHz) for $seconds s, region $region" \
  "you press the air unit's bind button (hold until the LED is red) AFTER the line '... rhythm LOCKED' appears" \
  "write the pairing to $DEV_ASSETS/pair on the goggles (it stays after a restart)"
need_goggles
need_mod
need_audit
confirm_transmit "$region"
[ "$DRY" = 1 ] || dev "mkdir -p $DEV_ASSETS" > /dev/null
join_run --live-tx --bind --channel=15 "--seconds=$seconds" "--region=$region"
[ "$DRY" = 1 ] && exit 0
logged "took us" || die "FAIL: the air unit did not take the pairing: see $LOG"
say "PASS: paired"
