#!/usr/bin/env bash
# Logic tests for docs/bench/scripts, with stand-ins for adb, tg, ssh, rsync and docker.
# No goggles, no network, nothing transmitted:  bash test/bench_scripts_test.sh
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
S=$ROOT/docs/bench/scripts
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
FAILS=0
PASSES=0
ok() { PASSES=$((PASSES + 1)); }
bad() { FAILS=$((FAILS + 1)); echo "FAIL: $CASE: $*"; sed 's/^/    out| /' "$T/out" | tail -n 15; sed 's/^/    log| /' "$STUB_LOG" | tail -n 8; }
has() { grep -qF -- "$1" "$STUB_LOG" && ok || bad "expected a call with '$1'"; }
hasnt() { grep -qF -- "$1" "$STUB_LOG" && bad "unexpected call with '$1'" || ok; }
says() { grep -qF -- "$1" "$T/out" && ok || bad "output lacks '$1'"; }
rc_is() { [ "$RC" = "$1" ] && ok || bad "exit $RC, wanted $1"; }
rc_fails() { [ "$RC" != 0 ] && ok || bad "exit 0, wanted a failure"; }
nocalls() { [ ! -s "$STUB_LOG" ] && ok || bad "expected no external calls"; }

mkdir -p "$T/bin"
cat > "$T/bin/adb" <<'STUB'
#!/usr/bin/env bash
echo "adb $*" >> "$STUB_LOG"
case "$1" in
  devices) echo "List of devices attached"; [ -n "${STUB_NODEV:-}" ] || printf 'G3SERIAL\tdevice\n' ;;
  shell)
    case "$2" in
      *ro.build.version.incremental*) echo "${STUB_FW:-38460}" ;;
      *boot_id*) echo "${STUB_BOOT:-boot-aaaa}" ;;
      *"tx-safe temps"*) echo "tx-safe: temps: ${STUB_TEMPS:-NOT MEASURED}" ;;
      *"tx-safe audit"*) echo "tx-safe: === AUDIT COMPLETE: ${STUB_AUDIT:-ALL PASS (errors=0)} ===" ;;
      *" join "*) printf '%s\n' "join: CH 15 (5839 MHz) ${STUB_JOIN:-DRYRUN (RF OFF) gain=0x15, ground 01020304, rhythm LOCKED}" ;;
      # the goggles' adbd passes no exit code on (tg's own adb.ts echoes it): answers are text
      "test -x"*"echo yes"*) [ -n "${STUB_NOBIN:-}" ] || echo yes ;;
      "test -s"*"echo yes"*) [ -n "${STUB_NOPAIR:-}" ] || echo yes ;;
      *) echo "stub device output" ;;
    esac ;;
esac
exit 0
STUB
for c in ssh rsync docker scp; do
  printf '#!/usr/bin/env bash\necho "%s $*" >> "$STUB_LOG"\n' "$c" > "$T/bin/$c"
done
chmod +x "$T"/bin/*

# a kit as 01-build-kit.sh leaves it
mk_kit() {
  rm -rf "$T/home"; mkdir -p "$T/home/kit/tinkerglass"
  cat > "$T/home/kit/tinkerglass/tg" <<'STUB'
#!/usr/bin/env bash
echo "tg $*" >> "$STUB_LOG"
case "$*" in
  "mod plan"*) echo "preview only: temporary install"; echo "add --confirm=$(printf 'a%.0s' $(seq 64))" ;;
  *) echo "tg ok" ;;
esac
STUB
  chmod +x "$T/home/kit/tinkerglass/tg"
  echo core > "$T/home/kit/core.zip"; echo mod > "$T/home/kit/fpvos.zip"
  (cd "$T/home/kit" && sha256sum core.zip fpvos.zip > SHA256SUMS)
}

export STUB_LOG=$T/log
# run SCRIPT ANSWERS [args...]; ANSWERS are the lines typed at the prompts
run() {
  local script=$1 answers=$2; shift 2
  : > "$STUB_LOG"
  printf "$answers" | PATH="$T/bin:$PATH" BENCH_HOME="$T/home" BENCH_SKIP_NODE_CHECK=1 bash "$S/$script" "$@" > "$T/out" 2>&1
  RC=$?
}

CASE="dry run calls nothing"
mk_kit
for s in 01-build-kit.sh 02-install.sh 03-audit.sh 04-receive.sh 05-pair.sh 06-link.sh 07-collect.sh 08-rollback.sh 09-temps.sh; do
  CASE="dry run: $s"
  run "$s" '' --dry-run
  rc_is 0; nocalls; says "dry-run"
done

CASE="install: nothing without consent"
mk_kit
run 02-install.sh 'no\nno\nno\n'
rc_fails; hasnt "mod apply"; hasnt "mod plan"

CASE="install: previews, then applies exactly that plan, to RAM"
mk_kit
run 02-install.sh 'yes\nyes\n'
rc_is 0
has "tg mod plan --bundle=$T/home/kit/core.zip $T/home/kit/fpvos.zip --temporary"
has "tg mod apply --bundle=$T/home/kit/core.zip $T/home/kit/fpvos.zip --temporary --confirm=aaaaaaaa"
hasnt "tg install"

CASE="install: a no at the second question applies nothing"
mk_kit
run 02-install.sh 'yes\nno\n'
rc_fails; has "mod plan"; hasnt "mod apply"

CASE="install: other goggle firmware is refused"
mk_kit
STUB_FW=99999 run 02-install.sh 'yes\nyes\nyes\n'
rc_fails; hasnt "tg "; says "01.00.1600"

CASE="install: a damaged kit is refused"
mk_kit; echo tampered >> "$T/home/kit/fpvos.zip"
run 02-install.sh 'yes\nyes\nyes\n'
rc_fails; hasnt "tg "

CASE="audit: asks first"
mk_kit
run 03-audit.sh 'no\n'
rc_fails; hasnt "tx-safe audit"

CASE="audit: a pass is noted for this boot"
mk_kit
run 03-audit.sh 'yes\n'
rc_is 0; has "tx-safe audit"; hasnt "--live-tx"
grep -qx boot-aaaa "$T/home/session/audit.pass" && ok || bad "no audit marker"

CASE="audit: a failure is not noted"
mk_kit
STUB_AUDIT="FAIL (errors=2)" run 03-audit.sh 'yes\n'
rc_fails; [ ! -e "$T/home/session/audit.pass" ] && ok || bad "marker after a failure"

CASE="mod not on the goggles: nothing runs"
mk_kit
STUB_NOBIN=1 run 03-audit.sh 'yes\n'
rc_fails; hasnt "tx-safe audit"
STUB_NOBIN=1 run 04-receive.sh 'yes\n'
rc_fails; hasnt " join "

CASE="temps: asks first, never transmits, says what it found"
mk_kit
run 09-temps.sh 'no\n'
rc_fails; hasnt "tx-safe temps"
run 09-temps.sh 'yes\n'
rc_is 0; has "tx-safe temps --seconds=60"; hasnt "--live-tx"; says "nobody measures them"
STUB_TEMPS="UNDECIDED" run 09-temps.sh 'yes\n'
rc_fails

CASE="receive: never --live-tx"
mk_kit
run 04-receive.sh 'yes\n'
rc_is 0; has " join --assets=/data/tinkerglass/data/fpvos --channel=15 --seconds=20"; hasnt "--live-tx"; hasnt "--bind"; says "LOCKED"

CASE="receive: asks first"
mk_kit
run 04-receive.sh 'no\n'
rc_fails; hasnt " join "

CASE="receive: --live-tx cannot be passed in"
mk_kit
run 04-receive.sh 'yes\n' --live-tx
rc_fails; hasnt " join "
CHANNEL='15 --live-tx' run 04-receive.sh 'yes\n'
rc_fails; hasnt " join "
SECONDS_RUN='20 --live-tx' run 04-receive.sh 'yes\n'
rc_fails; hasnt " join "

CASE="receive: no air unit heard is a failure"
mk_kit
STUB_JOIN="DRYRUN (RF OFF) gain=0x15, ground 01020304, rhythm NOT locked" run 04-receive.sh 'yes\n'
rc_fails

CASE="pair: refused without an audit"
mk_kit
run 05-pair.sh 'yes\nyes\nTRANSMIT\n'
rc_fails; hasnt " join "

CASE="pair: refused after a restart of the goggles"
mk_kit
run 03-audit.sh 'yes\n'
STUB_BOOT=boot-bbbb run 05-pair.sh 'yes\nyes\nTRANSMIT\n'
rc_fails; hasnt " join "

CASE="pair: the typed word is needed"
mk_kit
run 03-audit.sh 'yes\n'
run 05-pair.sh 'yes\nyes\nyes\n'
rc_fails; hasnt " join "

CASE="pair: antennas not confirmed"
mk_kit
run 03-audit.sh 'yes\n'
run 05-pair.sh 'no\nyes\nTRANSMIT\n'
rc_fails; hasnt " join "

CASE="pair: CH 15, bind, live"
mk_kit
run 03-audit.sh 'yes\n'
STUB_JOIN="LIVE-TX Band-4 gain=0x15, ground 01020304, pairing, rhythm LOCKED; air unit aabbccdd took us" run 05-pair.sh 'yes\nyes\nTRANSMIT\n'
rc_is 0; has " join --assets=/data/tinkerglass/data/fpvos --live-tx --bind --channel=15 --seconds=60 --region=auto"

CASE="pair: an air unit that did not take us is a failure"
mk_kit
run 03-audit.sh 'yes\n'
STUB_JOIN="LIVE-TX Band-4 rhythm LOCKED" run 05-pair.sh 'yes\nyes\nTRANSMIT\n'
rc_fails

CASE="link: needs the pair file"
mk_kit
run 03-audit.sh 'yes\n'
STUB_NOPAIR=1 run 06-link.sh 'yes\nyes\nTRANSMIT\n'
rc_fails; hasnt " join "

CASE="link: live on a listed channel only"
mk_kit
run 03-audit.sh 'yes\n'
CHANNEL=3 run 06-link.sh 'yes\nyes\nTRANSMIT\n'
rc_fails; hasnt " join "
CHANNEL=23 WIDTH=auto:20 STUB_JOIN="LIVE-TX Band-4 rhythm LOCKED" run 06-link.sh 'yes\nyes\nTRANSMIT\n'
rc_is 0; has "--live-tx --channel=23 --seconds=20 --region=auto --width=auto:20"; hasnt "--bind"

CASE="live: region is checked"
REGION='fcc; reboot' run 06-link.sh 'yes\nyes\nTRANSMIT\n'
rc_fails; hasnt " join "

CASE="collect: one archive"
mk_kit
run 04-receive.sh 'yes\n'
run 07-collect.sh ''
rc_is 0; has "tg logs --all --report="
A=$(ls "$T"/home/g3-bench-logs-*.tar.gz 2>/dev/null | head -n 1)
[ -n "$A" ] && ok || bad "no archive"
for f in fpvos.log tinkerglass.log dmesg.txt 04-receive; do
  tar -tzf "$A" 2>/dev/null | grep -q "$f" && ok || bad "archive lacks $f"
done

CASE="rollback: stock radio, temporary install ended, no uninstall"
mk_kit
run 08-rollback.sh 'yes\n'
rc_is 0; has "fpvos_view stock"; has "tg dev push --undo"; hasnt "uninstall"

CASE="rollback: asks first"
mk_kit
run 08-rollback.sh 'no\n'
rc_fails; hasnt "push --undo"

CASE="rollback: uninstall only when asked for, and confirmed"
mk_kit
run 08-rollback.sh 'yes\nno\n' --uninstall
hasnt "tg uninstall"
run 08-rollback.sh 'yes\nyes\n' --uninstall
has "tg uninstall"; hasnt "--purge"

echo "bench scripts: $PASSES checks passed, $FAILS failed"
[ "$FAILS" = 0 ]
