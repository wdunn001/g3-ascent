#!/usr/bin/env bash
# fpvos_view tx-safe audit: the transmit safety checks, with the power amplifier off.
. "$(dirname "$0")/lib.sh"
bench_start 03-audit "$@"
no_args
will "ask, then run 'fpvos_view tx-safe audit' on the goggles" \
  "which loads the mod's radio firmware into RAM, checks the calibration, limits and temperatures," \
  "does a transmit calibration looped back inside the chip with the power amplifier OFF," \
  "and puts DJI's radio firmware back" \
  "note a pass, which 05-pair.sh and 06-link.sh require until the goggles restart"
need_goggles
need_mod
[ "$DRY" = 1 ] || rm -f "$SESSION/audit.pass"
confirm "Run the audit? (O4 video stops while it runs; do not arm an O4 aircraft)" || die "not confirmed"
run adb shell "$DEV_BIN tx-safe audit 2>&1" || true
[ "$DRY" = 1 ] && exit 0
logged "AUDIT COMPLETE: ALL PASS" || die "the audit did NOT pass. Do not transmit. Restart the goggles, run 07-collect.sh and send the archive."
boot_id > "$SESSION/audit.pass"
say "audit passed"
