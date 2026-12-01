#!/bin/sh
# Build the host component and install into the selected PDP-10 prefix.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
: "${PDP10_PREFIX:?set PDP10_PREFIX}"
case "$PDP10_PREFIX" in /*) ;; *) PDP10_PREFIX="$PWD/$PDP10_PREFIX" ;; esac
export PDP10_PREFIX
: "${TMPDIR:=$HOME/tmp}"
export TMPDIR
mkdir -p "$TMPDIR"
. "$root/install-priv-v1.sh"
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
p10_install_select "$PDP10_PREFIX/bin" "$PDP10_PREFIX/bin/"* \
    "$PDP10_PREFIX/include" "$PDP10_PREFIX/include/"* \
    "$PDP10_PREFIX/share/daimos" "$PDP10_PREFIX/share/daimos/"* \
    "$PDP10_PREFIX/share/daimos/simh/"*
p10_install_run make install-built-v1 PDP10_PREFIX="$PDP10_PREFIX" SHARED_INSTALL="$shared"
if [ "$batch" = yes ]; then
    make -j"$JOBS" aap-batch-v1 PDP10_PREFIX="$PDP10_PREFIX"
    p10_install_bin pdp6-aap-batch-v1 pdp6-aap-batch-v1
    sh "$root/build-kn10-ks-batch-v1.sh"
    sh "$root/batch-v1/build-ts10-ks-v1.sh"
fi
