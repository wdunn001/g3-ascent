#!/usr/bin/env bash
# Receive only: fpvos_view join WITHOUT --live-tx. The goggles transmit nothing of ours.
#   CHANNEL=15 (0..41)  SECONDS_RUN=20
. "$(dirname "$0")/lib.sh"
bench_start 04-receive "$@"
[ ${#ARGS[@]} -eq 0 ] || die "this script takes no options but --dry-run (it must never transmit)"
channel=${CHANNEL:-15}
seconds=${SECONDS_RUN:-20}
need_number CHANNEL "$channel" 0 41
need_number SECONDS_RUN "$seconds" 1 600
will "ask, then listen for the air unit on channel $channel for $seconds s with 'fpvos_view join' (no --live-tx)" \
  "load the mod's radio firmware into RAM for that time, then put DJI's back" \
  "transmit nothing from the goggles. The AIR UNIT transmits whenever it is powered: antennas and fan first" \
  "expect the rhythm to lock and NO video: the air unit sends video only to a goggle that replies"
need_goggles
need_mod
confirm "Air unit powered, antennas on every port, fan on it. Listen now?" || die "not confirmed"
[ "$DRY" = 1 ] || dev "mkdir -p $DEV_ASSETS" > /dev/null
join_run "--channel=$channel" "--seconds=$seconds"
[ "$DRY" = 1 ] && exit 0
! logged "LIVE-TX" || die "the log says LIVE-TX: this must not happen. Restart the goggles and report it."
logged "DRYRUN (RF OFF)" || die "the receiver did not get as far as listening: see $LOG"
logged "rhythm LOCKED" || die "FAIL: no air unit heard on channel $channel (see the flashing guide and checklist)"
say "PASS: the goggles lock to the air unit's bursts, receive only"
