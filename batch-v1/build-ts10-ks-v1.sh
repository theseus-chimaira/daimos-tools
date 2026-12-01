#!/bin/sh
# Build in isolation; never change or clean the upstream source tree.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
source_dir=${TS10_SOURCE:-$HOME/git/ts10}
: "${PDP10_PREFIX:?set PDP10_PREFIX}"
. "$here/install-priv-v1.sh"
mkdir -p "${TMPDIR:-$HOME/tmp}"
work=$(mktemp -d "${TMPDIR:-$HOME/tmp}/p10run-ks10-batch-v1.XXXXXX")
printf 'Build directory: %s\n' "$work" >&2
cp -R "$source_dir/src" "$work/src"
(cd "$work/src" && patch -p1 < "$here/batch-v1/ts10-ks-v1.patch") >&2
cp "$here/batch-v1/ts10-ks-v1.c" "$here/p10run-batch-v1.h" "$work/src/pdp10/"
(cd "$work/src" && make clean && make -j2) > "$work/build-v1.log" 2>&1 || {
    tail -60 "$work/build-v1.log" >&2
    exit 1
}
cp "$work/src/ts10" "$work/ts10-ks-batch-v1"
printf 'Built: %s/ts10-ks-batch-v1\n' "$work" >&2
if [ "${P10BATCH_BUILD_ONLY:-0}" != 1 ]; then
    p10_install_bin "$work/ts10-ks-batch-v1" ts10-ks-batch-v1
fi
printf '%s/ts10-ks-batch-v1\n' "$work"
