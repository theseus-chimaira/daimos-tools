#!/usr/bin/env python3
"""Build PDP-6 or KA10 RTL reference runners."""
import argparse
import hashlib
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rtl", type=Path, required=True)
    parser.add_argument("--destination", type=Path, required=True)
    parser.add_argument("--verilator", default="verilator")
    parser.add_argument("--cpu", choices=("pdp6", "ka10"), default="ka10")
    parser.add_argument("--memory", choices=("161c", "ma10"), default="161c")
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    try:
        root = args.rtl.resolve()
        dest = args.destination.resolve()
        if args.cpu == "pdp6" and args.memory != "161c":
            raise ValueError("PDP-6 requires 161C memory")
        bench = Path(__file__).resolve().parent / ("rtl/p10perf-" + args.cpu + "-batch.sv")
        names = (("pdp6/apr.v" if args.cpu == "pdp6" else "ka10/ka10.v"), "rtl/helpers.v", "rtl/modules_50.v",
                 "rtl/dly_50.v", "rtl/onchip_ram.v", "common/memory_16k.v")
        files = [root / name for name in names] + [
            bench, bench.with_name("p10perf-" + args.cpu + "-system.sv")]
        # Match AAP's simulation-only power-on circuitry explicitly.
        defines = ["-Dsimulation"]
        if args.memory == "ma10":
            files.append(bench.with_name("p10perf-ka10-ma10.sv"))
            defines.append("-DKA10_MA10")
        else:
            files.append(root / "pdp6/core161c.v")
        if args.cpu == "pdp6":
            files.append(root / "pdp6/fast162_dp.v")
        if args.jobs < 1:
            raise ValueError("jobs must be positive")
        dest.mkdir(parents=True, exist_ok=False)
        version = subprocess.check_output([args.verilator, "--version"])
        digest = hashlib.sha256(version + args.memory.encode("ascii"))
        for path in files:
            digest.update(path.name.encode("ascii") + b"\0" + path.read_bytes())
        # DEC bit numbering runs from the most to the least significant bit.
        cmd = [args.verilator, "--binary", "--timing", "-Wno-ASCRANGE",
               "--timescale", "1ns/1ns",
               "--top-module", args.cpu + "_batch", "-j", str(args.jobs),
               "--Mdir", str(dest / "obj"), "-I" + str(root / "tb"),
               *defines, *map(str, files)]
        with (dest / "build.log").open("w") as log:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True,
                           cwd=dest)
        (dest / "model").write_text(digest.hexdigest() + "\n", encoding="ascii")
        (dest / "verilator").write_bytes(version)
        (dest / "memory").write_text(args.memory + "\n", encoding="ascii")
        (dest / "cpu").write_text(args.cpu + "\n", encoding="ascii")
        print(dest)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "build-p10perf-ka10-rtl: %s\n" % exc)


if __name__ == "__main__":
    main()
