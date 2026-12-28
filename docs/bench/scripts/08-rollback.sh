#!/usr/bin/env bash
# Back to stock: DJI's radio firmware, and the temporary install ended.
#   --uninstall     also remove any tinkerglass installed on /vendor (asks again; settings are kept)
#   --forget-pair   also delete the mod's pair file
. "$(dirname "$0")/lib.sh"
bench_start 08-rollback "$@"
uninstall=0 forget=0
for a in "${ARGS[@]}"; do
  case $a in --uninstall) uninstall=1 ;; --forget-pair) forget=1 ;; *) die "unknown argument: $a" ;; esac
done
will "ask, then put DJI's radio firmware back ('fpvos_view stock') and end the temporary install ('tg dev push --undo')" \
  "$([ $forget = 1 ] && echo "delete $DEV_ASSETS/pair" || echo "keep the pair file (--forget-pair deletes it)")" \
  "$([ $uninstall = 1 ] && echo "ask again, then 'tg uninstall'" || echo "leave a permanent tinkerglass install, if you had one, as it is")"
need_kit
need_node
need_goggles
confirm "Roll back now?" || die "not confirmed; nothing changed"
if [ "$DRY" = 1 ] || dev_true "test -x $DEV_BIN"; then
  run adb shell "$DEV_BIN stock 2>&1" || say "could not restore the radio: restarting the goggles does"
fi
run "$TG" dev push --undo
[ $forget = 0 ] || run adb shell "rm -f $DEV_ASSETS/pair"
if [ $uninstall = 1 ]; then
  if confirm "Remove tinkerglass from the goggles entirely, including a permanent install with other mods?"; then
    run "$TG" uninstall
  else
    say "not uninstalled"
  fi
fi
say "Now switch the goggles off and on: that clears the radio's RAM and SELinux, whatever happened above."
