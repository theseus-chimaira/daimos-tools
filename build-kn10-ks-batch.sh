#!/bin/sh
# Build only KS10 variants, without changing the upstream checkout.
set -eu
: "${JOBS:=2}"
case "$JOBS" in ''|*[!0-9]*|0) echo "invalid JOBS" >&2; exit 2;; esac
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source=${KLH10_SOURCE:-$HOME/git/klh10}
PDP10_PREFIX=${PDP10_PREFIX:-/usr/local}
prefix=$PDP10_PREFIX
. "$tools/install-priv.sh"
temp_root=${TMPDIR:-$HOME/tmp}
mkdir -p "$temp_root"
build=$(mktemp -d "$temp_root/p10run-kn10-ks-batch.XXXXXX")
printf 'Build directory: %s\n' "$build"
mkdir "$build/source" "$build/build"
cp -R "$source/src" "$source/mk" "$build/source/"
cp "$source/configure" "$source/config.guess" "$source/config.sub" \
   "$source/install-sh" "$source/LICENSE" "$build/source/"
cp "$tools/p10run-batch.h" "$tools/p10run-kn10-ks-batch.h" \
   "$build/source/src/"
python3 - "$build/source/src/klh10.c" <<'PY'
import pathlib
import sys
p = pathlib.Path(sys.argv[1])
s = p.read_bytes()
needle = b'void\nklh10_main(int argc,\n\t   char **argv)\n{'
if s.count(needle) != 1:
    raise SystemExit('Unrecognized klh10_main; refusing to patch')
s = s.replace(needle,
    b'#include "p10run-kn10-ks-batch.h"\n\n' + needle +
    b'\n    if (argc >= 2 && !strcmp(argv[1], "--batch")) {\n'
    b'        if (argc != 3) {\n'
    b'            fprintf(stderr, "usage: %s --batch request-path\\n", argv[0]);\n'
    b'            exit(125);\n'
    b'        }\n'
    b'        exit(p10ks_batch(argv[2]));\n'
    b'    }\n')
p.write_bytes(s)
PY
cd "$build/build"
"$build/source/configure" --bindir="$prefix/bin" --with-vde=no \
    --disable-bridge CFLAGS='-std=c99 -D_DEFAULT_SOURCE -fcommon' \
    > "$build/configure.log" 2>&1
for variant in ks ks-its; do
    case "$variant" in
        ks) pages=512 ;;
        ks-its) pages=256 ;;
    esac
    make -C "bld-$variant" -j"$JOBS" "kn10-$variant" \
        CONFFLAGS_USR="-DPAG_MAXPHYSPGS=$pages" \
        > "$build/build-$variant.log" 2>&1 || {
        tail -60 "$build/build-$variant.log" >&2
        exit 1
    }
    cp "bld-$variant/kn10-$variant" "$build/kn10-$variant-batch"
done
for variant in ks ks-its; do
    p10_install_bin "$build/kn10-$variant-batch" "kn10-$variant-batch"
    printf 'Installed: %s/bin/kn10-%s-batch --batch <request-path>\n' \
        "$prefix" "$variant"
done
