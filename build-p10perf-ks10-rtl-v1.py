#!/usr/bin/env python3
"""Build the optional KS10 timing runner from prepared v10 RTL.

Prepare the CPU with p10perf-ks10-rtl-prepare-v10.py first. Keep the
unique build directory: the generated ROM paths are absolute.
"""

import argparse
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rtl", type=Path, required=True)
    parser.add_argument("--destination", type=Path, required=True)
    parser.add_argument("--verilator", default="verilator")
    parser.add_argument("--verilator-root", type=Path)
    args = parser.parse_args()
    try:
        rtl = args.rtl.resolve()
        dest = args.destination.resolve()
        cpu = rtl / "fpga/ks10/cpu"
        rom = rtl / "microcode/V130R1/cram4k.mcr"
        bench = Path(__file__).resolve().parent / "rtl-v1/p10perf-ks10-batch-v1.sv"
        if not (cpu / "p10perf-ks10-mos-refresh-v1.sv").is_file():
            raise ValueError("expected prepared v10 MOS/refresh RTL")
        dest.mkdir(parents=True, exist_ok=False)
        env = os.environ.copy()
        if args.verilator_root:
            env["VERILATOR_ROOT"] = str(args.verilator_root.resolve())
        for kind in ("crom", "drom"):
            cmd = ["gawk"] + (["-v", "SERIALNUM=2020"] if kind == "crom" else [])
            with (dest / (kind + "-v1.dat")).open("w") as out:
                subprocess.run(cmd + ["-f", str(cpu / "useq" / (kind + ".awk")),
                                       str(rom)], stdout=out, check=True, env=env)
        files = [rtl / "fpga/ks10/ks10bus.sv", *sorted(cpu.glob("*.v")),
                 *sorted(cpu.glob("*.sv")), *sorted((cpu / "useq").glob("*.v")), bench]
        cmd = [args.verilator, "--binary", "--timing", "-Wno-fatal", "--top-module", "tb",
               "-j", "2", "--Mdir", str(dest / "obj-v1"), "-I"+str(cpu),
               "-I"+str(cpu / "useq"), "-DCLKFRQ=6666667",
               '-DCROM_DAT="'+str(dest / "crom-v1.dat")+'"',
               '-DDROM_DAT="'+str(dest / "drom-v1.dat")+'"', *map(str, files)]
        with (dest / "build-v1.log").open("w") as log:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True, env=env)
        print("P10PERF_KS_RTL_BUILD=" + str(dest))
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "build-p10perf-ks10-rtl-v1: %s\n" % exc)


if __name__ == "__main__":
    main()
