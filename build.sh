#!/bin/sh
# Build the host component and install into the selected PDP-10 prefix.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
: "${PDP10_PREFIX:?set PDP10_PREFIX}"
export PDP10_PREFIX
: "${TMPDIR:=$HOME/tmp}"
export TMPDIR
mkdir -p "$TMPDIR" "$PDP10_PREFIX/bin"
: "${JOBS:=2}"
case "$JOBS" in ''|*[!0-9]*|0) echo "invalid JOBS" >&2; exit 2;; esac
# DAIMOS owns the integrated object/link tools and host filesystem tools
# once installed. On a new prefix the standalone tools provide bootstrap.
# The runner and d6lz always belong to this repository.
cd "$root"
shared=auto
batch=no
for arg do
    case "$arg" in
        --bootstrap) shared=all ;;
        --with-batch) batch=yes ;;
        *) echo "usage: $0 [--bootstrap] [--with-batch]" >&2; exit 2;;
    esac
done
make -j"$JOBS" all PDP10_PREFIX="$PDP10_PREFIX"
make install PDP10_PREFIX="$PDP10_PREFIX" SHARED_INSTALL="$shared"
if [ "$batch" = yes ]; then
    make -j"$JOBS" install-aap-batch-v1 PDP10_PREFIX="$PDP10_PREFIX"
    sh "$root/build-kn10-ks-batch-v1.sh"
    sh "$root/batch-v1/build-ts10-ks-v1.sh"
fi
