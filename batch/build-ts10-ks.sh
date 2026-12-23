#!/bin/sh
# Build in isolation; never change or clean the upstream source tree.
set -eu
: "${JOBS:=2}"
case "$JOBS" in ''|*[!0-9]*|0) echo "invalid JOBS" >&2; exit 2;; esac
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
source_dir=${TS10_SOURCE:-$HOME/git/ts10}
: "${PDP10_PREFIX:?set PDP10_PREFIX}"
. "$here/install-priv.sh"
mkdir -p "${TMPDIR:-$HOME/tmp}"
work=$(mktemp -d "${TMPDIR:-$HOME/tmp}/p10run-ks10-batch.XXXXXX")
printf 'Build directory: %s\n' "$work" >&2
cp -R "$source_dir/src" "$work/src"
(cd "$work/src" && patch -p1 < "$here/batch/ts10-ks.patch") >&2
cp "$here/batch/ts10-ks.c" "$here/p10run-batch.h" "$work/src/pdp10/"
(cd "$work/src" && make clean && make -j"$JOBS") > "$work/build.log" 2>&1 || {
    tail -60 "$work/build.log" >&2
    exit 1
}
cp "$work/src/ts10" "$work/ts10-ks-batch"
printf 'Built: %s/ts10-ks-batch\n' "$work" >&2
if [ "${P10BATCH_BUILD_ONLY:-0}" != 1 ]; then
    p10_install_bin "$work/ts10-ks-batch" ts10-ks-batch
fi
printf '%s/ts10-ks-batch\n' "$work"
