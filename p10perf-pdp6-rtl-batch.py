#!/usr/bin/env python3
"""PDP-6 Type 166 architectural reference through p10run.

This restricted, headless 16K/Type 162 batch is not a physical timing
oracle and does not admit interrupts, traps or external I/O.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--batch", type=Path, required=True)
    args = parser.parse_args()
    try:
        # Use the same canonical absolute DXR decoder as the KA10 adapter.
        root = Path(__file__).resolve().parent
        common = root / "p10perf-ks10-rtl-batch.py"
        if not common.is_file():
            common = root / "p10perf-ks10-rtl-batch"
        base, entry, budget, addresses, words, bss = runpy.run_path(
            str(common))["request"](args.batch)
        endcode = base + len(words)
        endimage = endcode + bss
        if endimage > 16384 or any(a >= 16384 for a in addresses):
            raise ValueError("outside original 16K memory")
        default = root.parent / "share/daimos-tools/pdp6-rtl/161c"
        build = Path(os.environ.get("P10PERF_PDP6_RTL_BUILD", str(default))).resolve()
        binary = build / "obj/Vpdp6_batch"
        if (build / "cpu").read_text().strip() != "pdp6" or (build / "memory").read_text().strip() != "161c":
            raise ValueError("wrong PDP-6 reference model")
        source_id = (build / "model").read_text().strip()
        if not re.fullmatch(r"[a-f0-9]{64}", source_id):
            raise ValueError("invalid RTL model identity")
        digest = hashlib.sha256(source_id.encode("ascii"))
        for path in (Path(__file__).resolve(), common, binary):
            with path.open("rb") as stream:
                for block in iter(lambda: stream.read(65536), b""):
                    digest.update(block)
        tmp = Path(os.environ.get("TMPDIR") or Path.home() / "tmp")
        tmp.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="pdp6-rtl-guest.", dir=tmp) as path:
            d = Path(path)
            fixture = d / "guest.mem"
            fixture.write_text("@%x\n" % base + "".join("%09x\n" % w for w in words),
                               encoding="ascii")
            examine = d / "examine"
            examine.write_text("".join("%o\n" % a for a in addresses), encoding="ascii")
            result = subprocess.run([str(binary), "+fixture="+str(fixture),
                                     "+examine="+str(examine), "+entry=%d" % entry,
                                     "+base=%d" % base, "+endcode=%d" % endcode,
                                     "+endimage=%d" % endimage,
                                     "+budget=%d" % budget], cwd=d, capture_output=True,
                                    text=True, check=True)
        records = [line for line in result.stdout.splitlines() if line.startswith("P10RUN_")]
        if len(records) != len(addresses) + 1:
            raise ValueError("incomplete PDP-6 RTL result")
        stop = re.fullmatch(r"P10RUN_STOP_V1 (HALT|STEP_LIMIT) ([0-7]{6}) ([0-9]+)", records[0])
        if (not stop or not 1 <= int(stop[3]) <= budget or
                (stop[1] == "HALT" and not 0o20 <= int(stop[2], 8) < 0o40000) or
                (stop[1] == "STEP_LIMIT" and int(stop[3]) != budget)):
            raise ValueError("invalid PDP-6 RTL stop")
        for i, address in enumerate(addresses):
            if not re.fullmatch(r"P10RUN_WORD_V1 %d %06o [0-7]{12}" % (i, address), records[i+1]):
                raise ValueError("invalid PDP-6 RTL readback")
        print("PDP6_RTL_MODEL", digest.hexdigest(), "TYPE166-161C-162", file=sys.stderr)
        print("\n".join(records))
    except subprocess.CalledProcessError as exc:
        print(exc.stdout or "", exc.stderr or "", file=sys.stderr)
        parser.exit(125, "PDP-6 RTL execution failed\n")
    except (OSError, ValueError, KeyError) as exc:
        parser.exit(125, "PDP-6 RTL: %s\n" % exc)


if __name__ == "__main__":
    main()
