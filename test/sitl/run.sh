#!/usr/bin/env bash
# The whole loop, one command: test/sitl/run.sh [scenario ...]
# Fetches the air unit's sources if they are not there (fetch.sh), builds, and runs the checks of the parts and all scenarios, SITL_JOBS (4) at a time.
# The output of each, and the logs of both programs, go to build/sitl/out. SPDX-License-Identifier: AGPL-3.0-or-later
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
OUT=${SITL_OUT:-build/sitl}
[ -n "${SITL_SRC:-}" ] || [ -d build/sitl/src/kestrel-air ] || test/sitl/fetch.sh || exit 1
test/sitl/build.sh || exit 1
mkdir -p "$OUT/out"
export SITL_TMP=${SITL_TMP:-$(mktemp -d)}
one() { # name[=arg]
    local n=$1 t=$SECONDS r
    case $n in
    phy_test | radio_test) "$OUT/$n" > "$OUT/out/$n.txt" 2>&1; r=$? ;;
    *) ARG=${n#*=} LOG_TO=$OUT/out/$n.log SITL_TMP=$SITL_TMP/$n timeout "${SITL_TIMEOUT:-1800}" "$OUT/loop_test" "${n%%=*}" > "$OUT/out/$n.txt" 2>&1; r=$? ;;
    esac
    echo "$([ $r = 0 ] && echo "ok  " || echo "FAIL") $n ($((SECONDS - t)) s)"
    [ $r = 0 ] || { grep 'FAIL\|^sim:' "$OUT/out/$n.txt" || tail -5 "$OUT/out/$n.txt"; } | sed 's/^/       /'
    return $r
}
export -f one; export OUT
[ $# -gt 0 ] || set -- phy_test radio_test pair unpaired wide ten newcomer rates power noise osd heat replies fades reboot restart echo crystal=-9 crystal=11 blackout=300 blackout=3000
printf '%s\n' "$@" | xargs -P "${SITL_JOBS:-4}" -I{} bash -c 'one {}'
r=$?
[ $r = 0 ] && echo "sitl: ok" || echo "sitl: FAILED"
exit $((r != 0))
