#!/usr/bin/env bash
# Temporary (RAM) install of tinkerglass and the mod: a restart of the goggles removes it.
. "$(dirname "$0")/lib.sh"
bench_start 02-install "$@"
no_args
will "check the kit and the goggles (one ADB device, firmware 01.00.1600)" \
  "if ADB is off: ask, then switch it on over USB (tg adb)" \
  "ask, then preview the install (tg mod plan; makes SELinux permissive until a restart)" \
  "ask, then install that exact plan into RAM (tg mod apply --temporary); the stock menu restarts" \
  "start no session: nothing of the mod transmits"
need_kit
need_node
if [ "$DRY" = 1 ]; then
  say "[dry-run] would run: tg adb; tg mod plan ... --temporary; tg mod apply ... --temporary --confirm=HASH"
  confirm "Preview the install?"
  confirm "Install this plan into the goggles' RAM?"
  exit 0
fi
command -v adb > /dev/null || die "adb is not installed: run 00-check-laptop.sh"
if ! goggles_present; then
  confirm "No ADB device. Switch ADB on over USB (the goggles' USB mode changes)?" || die "not confirmed"
  run "$TG" adb
  goggles_present || die "still no ADB device"
fi
need_firmware
zips=("$KIT/core.zip" "$KIT/fpvos.zip")
plan=(--bundle="${zips[0]}" "${zips[1]}" --temporary)
confirm "Preview the install? (changes nothing but SELinux, until a restart)" || die "not confirmed"
run "$TG" mod plan "${plan[@]}"
hash=$(grep -oE -- '--confirm=[0-9a-f]{64}' "$LOG" | tail -n 1) || die "no plan: see above"
confirm "Read the plan above. Install it into the goggles' RAM?" || die "not installed; the goggles are unchanged"
run "$TG" mod apply "${plan[@]}" "$hash"
need_mod
say "installed. Do NOT choose FPVOS in Select Aircraft or anything under Mods > fpvOS: those transmit."
