#!/bin/sh
# Build the opt-in KS10 reference observer, not the production runner.
set -eu
tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source=${KLH10_SOURCE:-$HOME/git/klh10}
PDP10_PREFIX=${PDP10_PREFIX:-/usr/local}
prefix=$PDP10_PREFIX
. "$tools/install-priv-v1.sh"
temp_root=${TMPDIR:-$HOME/tmp}
mkdir -p "$temp_root"
build=$(mktemp -d "$temp_root/p10run-kn10-ks-perf-v1.XXXXXX")
printf 'Build directory: %s\n' "$build"
mkdir "$build/source" "$build/build"
cp -R "$source/src" "$source/mk" "$build/source/"
cp "$source/configure" "$source/config.guess" "$source/config.sub" \
   "$source/install-sh" "$source/LICENSE" "$build/source/"
cp "$tools/p10run-batch-v1.h" "$tools/p10perf-ks10-v1.h" "$build/source/src/"
cp "$tools/p10run-kn10-ks-batch-v1.h" "$build/source/src/"
python3 - "$build/source/src" <<'PYHOOK'
from pathlib import Path
import hashlib
import sys
root = Path(sys.argv[1])
p = root / "kn10cpu.c"
s = p.read_bytes()
needle = b'#include "kn10cpu.h"'
assert s.count(needle) == 1
s = s.replace(needle, needle + b'\n#include "p10perf-ks10-v1.h"')
needle = b'\t/* EXECUTE! */\n\tPC_ADDXCT(op_xct(iw_op(instr), iw_ac(instr), ea));'
start = s.index(b"static int\napr_walk(void)")
end = s.index(b"static void\napr_fly(void)", start)
walk = s[start:end]
assert walk.count(needle) == 1
walk = walk.replace(needle, b'\t{\n\t    unsigned perf_pc = ks_active ? PC_30 : 0;\n\t    int restricted = ks_active && (cpu.mr_paging || cpu.mr_usrmode);\n' + needle +
    b'\n\t    if (ks_active) p10ks_perf_record(instr, ea, perf_pc, restricted);\n\t}')
s = s[:start] + walk + s[end:]
needle = b'apr_int(void)\n{'
assert s.count(needle) == 1
s = s.replace(needle, needle + b'\n    if (ks_active) ks_invalid = 1;')
# These routines can execute an instruction outside apr_walk.
# Only actual trap/PI dispatch invalidates the profile, not clock polling.
for signature, count in ((b'trap_xct(void)\n{', 1),
                         (b'pi_xct(register int lev)\n{', 2)):
    assert s.count(signature) == count
    s = s.replace(signature, signature + b'\n    if (ks_active) ks_invalid = 1;')
p.write_bytes(s)
p = root / "p10run-kn10-ks-batch-v1.h"
s = p.read_text()
needle = "    PC_SET(entry);"
assert s.count(needle) == 1
s = s.replace(needle, "    extern void p10ks_perf_start(void);\n    extern void p10ks_perf_finish(const char *, unsigned long);\n    p10ks_perf_start();\n" + needle)
needle = "    *pc = PC_30;\n    return reason;"
assert s.count(needle) == 1
p.write_text(s.replace(needle, "    p10ks_perf_finish(reason, *count);\n" + needle))
h = hashlib.sha256()
for p in sorted(root.glob("*")):
    if p.is_file():
        h.update(p.name.encode("ascii") + b"\0" + p.read_bytes())
p = root / "p10perf-ks10-v1.h"
p.write_text('#define P10PERF_KS_ID "' + h.hexdigest() + '"\n' + p.read_text())
PYHOOK
python3 - "$build/source/src/klh10.c" <<'PY'
import pathlib
import sys
p = pathlib.Path(sys.argv[1])
s = p.read_bytes()
needle = b'void\nklh10_main(int argc,\n\t   char **argv)\n{'
if s.count(needle) != 1:
    raise SystemExit('Unrecognized klh10_main; refusing to patch')
s = s.replace(needle,
    b'#include "p10run-kn10-ks-batch-v1.h"\n\n' + needle +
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
make -C bld-ks -j2 kn10-ks CONFFLAGS_USR="-DPAG_MAXPHYSPGS=512" \
    > "$build/build-ks.log" 2>&1 || {
    tail -60 "$build/build-ks.log" >&2
    exit 1
}
p10_install_bin "$build/build/bld-ks/kn10-ks" kn10-ks-perf-v1
printf 'Installed: %s/bin/kn10-ks-perf-v1 --batch <request-path>\n' "$prefix"
