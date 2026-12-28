#!/usr/bin/env bash
# Builds the kit on the lab host and fetches it. Nothing is compiled on this laptop.
#   LAB=user@host  LAB_BASE=/srv/data/scratch/g3/ascent-bench  LAB_IMAGE=g3-build
. "$(dirname "$0")/lib.sh"
LAB=${LAB:-vinez@192.168.1.57}
LAB_BASE=${LAB_BASE:-/srv/data/scratch/g3/ascent-bench}
LAB_IMAGE=${LAB_IMAGE:-g3-build}
TG_REPO=${TG_REPO:-ssh://forgejo-mz/tinkerglass-ref/tinkerglass.git}
TG_COMMIT=eb2565f912d19e5fab2853eb9e11d4b196644c86
REPO=$(cd "$(dirname "$0")/../../.." && pwd)

bench_start 01-build-kit "$@"
no_args
will "fetch tinkerglass at $TG_COMMIT" \
  "copy it and this repository's HEAD to $LAB:$LAB_BASE" \
  "build there in the docker image $LAB_IMAGE (container g3-ascent-bench-build)" \
  "put the kit in $KIT, replacing an older one; remove the copy on the lab host" \
  "nothing is installed on the goggles and nothing transmits"
if [ "$DRY" = 1 ]; then say "[dry-run] would run git, ssh, rsync and docker as listed"; exit 0; fi

[ -z "$(git -C "$REPO" status --porcelain -- . ':!docs' ':!test')" ] ||
  die "uncommitted changes outside docs/ and test/: the kit is built from HEAD"
commit=$(git -C "$REPO" rev-parse HEAD)
stage=$BENCH_HOME/stage
rm -rf "$stage"
mkdir -p "$stage/mod" "$BENCH_HOME/cache"
[ -d "$BENCH_HOME/cache/tinkerglass" ] || run git clone "$TG_REPO" "$BENCH_HOME/cache/tinkerglass"
mkdir "$stage/tinkerglass"
git -C "$BENCH_HOME/cache/tinkerglass" archive "$TG_COMMIT" | tar -x -C "$stage/tinkerglass"
git -C "$REPO" archive "$commit" | tar -x -C "$stage/mod"
printf 'mod %s\ntinkerglass %s\n' "$commit" "$TG_COMMIT" > "$stage/VERSIONS"
cat > "$stage/build.sh" <<'BUILD'
set -eu
cd /w/tinkerglass
pnpm install --frozen-lockfile --package-import-method=copy --store-dir=/w/store
json_zip() { node -e 'const l=require("fs").readFileSync(0,"utf8").trim().split("\n").pop();console.log(JSON.parse(l).zip)'; }
core=$(./tg dev build --core-only --json | json_zip)
mod=$(./tg dev pack --dir=/w/mod --json | json_zip)
mkdir /w/kit
cp "$core" /w/kit/core.zip
cp "$mod" /w/kit/fpvos.zip
cp /w/VERSIONS /w/kit/
cp -a /w/tinkerglass /w/kit/tinkerglass
rm -rf /w/kit/tinkerglass/out
cd /w/kit
sha256sum core.zip fpvos.zip > SHA256SUMS
tar -czf /w/kit.tar.gz .
BUILD

remote=$(ssh "$LAB" "mkdir -p '$LAB_BASE' && mktemp -d '$LAB_BASE/kit.XXXXXX'" < /dev/null)
case $remote in "$LAB_BASE"/kit.*) ;; *) die "could not make a directory on the lab host" ;; esac
trap 'ssh "$LAB" "rm -rf \"$remote\"" < /dev/null || say "remove $remote on the lab host by hand"' EXIT
run rsync -a "$stage/" "$LAB:$remote/"
run ssh "$LAB" "docker run --rm --name g3-ascent-bench-build --cpus 4 --memory 8g --user \$(id -u):\$(id -g) -e HOME=/tmp -e CI=true -v '$remote':/w $LAB_IMAGE sh /w/build.sh"
run rsync -a "$LAB:$remote/kit.tar.gz" "$BENCH_HOME/kit.tar.gz"
rm -rf "$KIT.new" "$stage"
mkdir -p "$KIT.new"
tar -xzf "$BENCH_HOME/kit.tar.gz" -C "$KIT.new"
(cd "$KIT.new" && sha256sum -c SHA256SUMS) || die "the fetched kit is damaged"
rm -rf "$KIT"
mv "$KIT.new" "$KIT"
say "kit ready in $KIT"
cat "$KIT/VERSIONS" "$KIT/SHA256SUMS" | tee -a "$LOG"
