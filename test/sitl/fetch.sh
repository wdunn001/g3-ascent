#!/usr/bin/env bash
# The air unit's firmware sources the loop is built with, at the commits fpvOS 57a0ec5 pins. Nothing of them is kept in this repository:
#   Open8030     MIT      the AR8030's firmware (air unit role)
#   kestrel-air  GPL-3.0  the air unit's application
# Each keeps its own licence. The programs built here are for testing on this machine and are not passed on.
#
#   fetch.sh [directory]      (default: build/sitl/src). SITL_FORGE: where from.
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
DIR=${1:-build/sitl/src}
FORGE=${SITL_FORGE:-ssh://forgejo-mz/gehee-ref}
get() { # name, commit
    if [ -d "$DIR/$1/.git" ] && [ "$(git -C "$DIR/$1" rev-parse HEAD)" = "$2" ]; then return; fi
    rm -rf "${DIR:?}/$1"
    git init -q "$DIR/$1"
    git -C "$DIR/$1" fetch -q --depth 1 "$FORGE/$1.git" "$2"
    git -C "$DIR/$1" checkout -q FETCH_HEAD
    echo "$1 $2"
}
mkdir -p "$DIR"
get Open8030 c57b7bb5a8f6f21b650c6ddde64432e6cb006f49
get kestrel-air 248da6ef380c7a7e84b889d94908eb25a925d503
