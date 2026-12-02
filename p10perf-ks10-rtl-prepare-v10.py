#!/usr/bin/env python3
"""Integrate periodic array refresh with private KS10 MOS arbitration."""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import shutil

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_v9", HERE / "p10perf-ks10-rtl-prepare-v9.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    cpu = destination / "fpga/ks10/cpu"
    for name in ("mos-port-v4", "refresh-v1", "mos-refresh-v1"):
        filename = "p10perf-ks10-" + name + ".sv"
        shutil.copyfile(HERE / "rtl-v1" / filename, cpu / filename)
    (cpu / "p10perf-ks10-mos-port-v3.sv").unlink()
    p = cpu / "cpu.sv"
    s = p.read_text(encoding="ascii")
    old = "p10perf_ks10_mos_port_v3 uMOS"
    if s.count(old) != 1:
        raise ValueError("unexpected memory port instance")
    s = s.replace(old, "p10perf_ks10_mos_refresh_v1 uMOS")
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-v10: %s\n" % exc)


if __name__ == "__main__":
    main()
