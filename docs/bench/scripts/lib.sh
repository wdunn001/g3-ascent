# Shared by the bench scripts. Source it, then call: bench_start NAME "$@"
# shellcheck shell=bash
set -euo pipefail

BENCH_HOME=${BENCH_HOME:-$HOME/g3-bench}
KIT=$BENCH_HOME/kit
SESSION=$BENCH_HOME/session
TG=$KIT/tinkerglass/tg
DEV_BIN=/vendor/tinkerglass/current/mods/fpvos/bin/fpvos_view
DEV_ASSETS=/data/tinkerglass/data/fpvos
DEV_FW_BUILD=38460 # ro.build.version.incremental of firmware 01.00.1600 (preload/aircraft.c)

DRY=${DRY_RUN:-0}
ARGS=()
LOG=/dev/null

say() { printf '%s\n' "$*"; }
die() { printf 'STOP: %s\n' "$*" >&2; exit 1; }

bench_start() {
  local name=$1 a
  shift
  for a in "$@"; do
    if [ "$a" = --dry-run ]; then DRY=1; else ARGS+=("$a"); fi
  done
  if [ "$DRY" = 1 ]; then
    say "[dry-run] nothing below is executed and nothing is written"
  else
    mkdir -p "$SESSION"
    LOG=$SESSION/$name-$(date +%Y%m%d-%H%M%S).log
    : > "$LOG"
  fi
}

no_args() { [ ${#ARGS[@]} -eq 0 ] || die "unknown argument: ${ARGS[*]}"; }

will() { say "This script will:"; local l; for l in "$@"; do say "  - $l"; done; }

# confirm "question" [word]: true only if the word (default yes) is typed
confirm() {
  local word=${2:-yes} answer=
  if [ "$DRY" = 1 ]; then say "[dry-run] would ask: $1 (type $word)"; return 0; fi
  printf '%s\nType %s to go on: ' "$1" "$word"
  read -r answer || answer=
  echo
  [ "$answer" = "$word" ]
}

# run a command, its output also in the log
run() {
  say "+ $*" | tee -a "$LOG"
  [ "$DRY" = 1 ] && return 0
  "$@" < /dev/null 2>&1 | tee -i -a "$LOG"
}

# a query on the goggles, quiet
dev() { adb shell "$1" < /dev/null | tr -d '\r'; }

# the goggles' adbd passes no exit code on, so the answer is text
dev_true() { [ "$(dev "$1 && echo yes")" = yes ]; }

# tg needs Node >= 24; Fedora installs it as node-24 next to an older node
need_node() {
  [ -n "${BENCH_SKIP_NODE_CHECK:-}" ] && return 0
  [ "$DRY" = 1 ] && return 0
  local major
  major=$(node -p 'process.versions.node.split(".")[0]' 2>/dev/null || echo 0)
  [ "$major" -ge 24 ] && return 0
  command -v node-24 > /dev/null || die "Node 24 or newer is needed: run 00-check-laptop.sh"
  mkdir -p "$BENCH_HOME/nodebin"
  ln -sf "$(command -v node-24)" "$BENCH_HOME/nodebin/node"
  PATH=$BENCH_HOME/nodebin:$PATH
}

need_kit() {
  [ "$DRY" = 1 ] && return 0
  [ -x "$TG" ] || die "no kit in $KIT: run 01-build-kit.sh first"
  (cd "$KIT" && sha256sum --quiet -c SHA256SUMS) || die "the kit in $KIT does not match its SHA256SUMS: build it again"
}

goggles_present() {
  local n
  n=$(adb devices | awk -v s="${ANDROID_SERIAL:-}" 'NR > 1 && $2 == "device" && (s == "" || $1 == s)' | wc -l)
  [ "$n" -le 1 ] || die "more than one ADB device: set ANDROID_SERIAL"
  [ "$n" -eq 1 ]
}

need_goggles() {
  [ "$DRY" = 1 ] && { say "[dry-run] would check for one ADB device and firmware 01.00.1600"; return 0; }
  command -v adb > /dev/null || die "adb is not installed: run 00-check-laptop.sh"
  goggles_present || die "no goggles over ADB: run 02-install.sh, or ./tg adb"
  need_firmware
}

need_firmware() {
  local build
  build=$(dev 'getprop ro.build.version.incremental')
  [ "$build" = "$DEV_FW_BUILD" ] || die "these goggles report build '$build'; only firmware 01.00.1600 (build $DEV_FW_BUILD) is supported. Do not update them."
}

need_mod() {
  [ "$DRY" = 1 ] && return 0
  dev_true "test -x $DEV_BIN" || die "the mod is not on the goggles (a restart removes the temporary install): run 02-install.sh"
}

boot_id() { dev 'cat /proc/sys/kernel/random/boot_id'; }

# 03-audit.sh passed since the goggles were last started
need_audit() {
  [ "$DRY" = 1 ] && { say "[dry-run] would require a passed tx-safe audit from this start of the goggles"; return 0; }
  [ -f "$SESSION/audit.pass" ] && [ "$(cat "$SESSION/audit.pass")" = "$(boot_id)" ] ||
    die "no passed tx-safe audit since the goggles started: run 03-audit.sh"
}

need_number() { # name value min max
  case $2 in '' | *[!0-9]*) die "$1 must be a number, got '$2'" ;; esac
  [ "$2" -ge "$3" ] && [ "$2" -le "$4" ] || die "$1 must be $3..$4, got $2"
}

need_region() {
  case $1 in auto | ce | fcc | [0-9] | 1[0-4]) ;; *) die "REGION must be auto, ce, fcc or 0..14, got '$1'" ;; esac
}

# join JOIN_ARGS...: fpvos_view join on the goggles; Ctrl-C ends it there too, and it puts DJI's radio firmware back
join_run() {
  local cmd="$DEV_BIN join --assets=$DEV_ASSETS $* 2>&1"
  say "+ adb shell $cmd" | tee -a "$LOG"
  [ "$DRY" = 1 ] && return 0
  trap 'say "stopping the receiver on the goggles"; adb shell "pkill -INT -f \"fpvos_view join\"" < /dev/null || true' INT TERM
  adb shell "$cmd" < /dev/null | tee -i -a "$LOG" || say "adb ended with an error" | tee -a "$LOG"
  trap - INT TERM
}

logged() { grep -qF -- "$1" "$LOG"; }

# the two questions and the typed word before anything goes on air
confirm_transmit() {
  confirm "Antennas are on EVERY port of the air unit, and a fan blows on it?" || die "not confirmed"
  confirm "The goggles will transmit on 5.8 GHz (REGION=$1). You have checked this is allowed where you are?" || die "not confirmed"
  confirm "Start transmitting?" TRANSMIT || die "not confirmed"
}
