#!/usr/bin/env python3
"""Experimental KS10 RTL batch adapter for linked compiler fixtures.

Use the prepared v10 CPU, not DSKFA class-cost proxies. The built RTL
owns guest execution; the adapter only loads DXR, checks aggregate
accounting, and translates the batch protocol. No default backend changes.
"""

import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

LIMIT = 0o400000


def require(ok, message):
    if not ok:
        raise ValueError(message)


def number(text, radix):
    digits = r"[0-7]+" if radix == 8 else r"[0-9]+"
    require(re.fullmatch(digits, text), "invalid batch number")
    return int(text, radix)


def request(path):
    raw = path.read_text(encoding="utf-8")
    lines = raw.splitlines()
    require(raw.endswith("\n") and len(lines) >= 5 and
            lines[0] == "P10RUN_BATCH_V1", "invalid batch header")
    base, entry, budget = (number(s, radix) for s, radix in
                           zip(lines[2:5], (8, 8, 10)))
    addresses = [number(s, 8) for s in lines[5:]]
    require(0o1000 <= base <= entry < LIMIT and 0 < budget <= 2**40 and
            all(a < LIMIT for a in addresses), "unsupported batch range")
    # Canonical DXR: little-endian 36-bit words, a 3-word header, initialized
    # image, then zero relocation words. Require an absolute image.
    data = Path(lines[1]).read_bytes()
    require(len(data) >= 24 and len(data) % 8 == 0, "invalid DXR length")
    words = [int.from_bytes(data[i:i+8], "little") for i in range(0,len(data),8)]
    require(all(w < 2**36 for w in words), "invalid DXR word")
    h, size, meta = words[:3]
    count, bss = size >> 18, size & 0o177777
    require(h >> 18 == 0o447062 and 1 <= (meta & 0o777777) <= 1024 and
            meta >> 18 <= count and entry == base+(h&0o777777) and
            entry < base+count and base+count+bss <= LIMIT and
            len(words) == 3+count+(count+35)//36 and
            not any(words[3+count:]), "unsupported DXR image")
    return base, entry, budget, addresses, words[3:3+count], bss


def model_id(build):
    digest = hashlib.sha256()
    for path in (Path(__file__).resolve(), build / "obj-v1/Vtb",
                 build / "crom-v1.dat", build / "drom-v1.dat"):
        with path.open("rb") as inp:
            for block in iter(lambda: inp.read(65536), b""):
                digest.update(block)
    return digest.hexdigest()


def decode(output, addresses, budget, base, count):
    records = [line for line in output.splitlines() if
               line.startswith(("P10RUN_", "KSRTL_"))]
    require(len(records) >= len(addresses)+3, "incomplete RTL result")
    stop = re.fullmatch(r"P10RUN_STOP_V1 HALT ([0-7]{6}) ([0-9]+)",records[0])
    require(stop and 1 <= int(stop[2]) <= budget and
            base <= int(stop[1],8) < base+count, "invalid RTL stop")
    for i, address in enumerate(addresses):
        require(re.fullmatch(r"P10RUN_WORD_V1 %d %06o [0-7]{12}" %
                             (i,address), records[i+1]), "invalid RTL examine")
    header = re.fullmatch(r"KSRTL_BATCH_V1" + r" ([0-9]+)"*4,
                          records[len(addresses)+1])
    require(header and records[-1] == "KSRTL_END_V1", "invalid RTL profile")
    total, ticks, hits, traps = map(int,header.groups())
    counts = {}
    for line in records[len(addresses)+2:-1]:
        row = re.fullmatch(r"KSRTL_OP_V1 ([0-7]{3}) ([0-9]+) ([0-9]+)",line)
        require(row and row[1] not in counts and 0 < int(row[2]) <= int(row[3]),
                "invalid RTL opcode totals")
        counts[row[1]] = (int(row[2]),int(row[3]))
    require(total+1 == int(stop[2]) and total == sum(n for n,t in counts.values()) and
            ticks == sum(t for n,t in counts.values()), "inconsistent RTL totals")
    return records[:len(addresses)+1], total, ticks, hits, traps, counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--batch", type=Path, required=True)
    args = parser.parse_args()
    try:
        build = Path(os.environ["P10PERF_KS_RTL_BUILD"]).resolve()
        base, entry, budget, addresses, words, bss = request(args.batch)
        model = model_id(build)
        tmp = Path(os.environ.get("TMPDIR") or Path.home()/"tmp")
        tmp.mkdir(parents=True,exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="p10perf-ks10-rtl-guest-v1.",dir=tmp) as name:
            d = Path(name)
            fixture = d/"guest-v1.mem"
            examine = d/"examine-v1.txt"
            with fixture.open("w",encoding="ascii") as out:
                out.write("@%x\n" % base)
                for w in words:
                    out.write("%09x\n" % w)
                for _ in range(bss):
                    out.write("000000000\n")
            examine.write_text("".join("%o\n" % a for a in addresses),encoding="ascii")
            proc = subprocess.run([str(build/"obj-v1/Vtb"), "+fixture="+str(fixture),
                "+examine="+str(examine), "+entry=%d" % entry, "+base=%d" % base,
                "+endcode=%d" % (base+len(words)), "+budget=%d" % budget],
                cwd=d, capture_output=True,text=True)
            require(proc.returncode == 0, "RTL rejected guest: " +
                    (proc.stdout+proc.stderr)[-2000:])
            records,total,ticks,hits,traps,counts = decode(proc.stdout,addresses,budget,base,len(words))
        print("\n".join(records))
        print("P10PERF_KS_RTL_V1",model,total,ticks,hits,traps,file=sys.stderr)
        for op,(n,t) in sorted(counts.items()):
            print("P10PERF_KS_RTL_OP_V1",op,n,t,file=sys.stderr)
        print("P10PERF_KS_RTL_END_V1",file=sys.stderr)
    except (OSError,ValueError,KeyError) as exc:
        parser.exit(125,"p10perf-ks10-rtl-batch-v1: %s\n" % exc)


if __name__ == "__main__":
    main()
