#!/usr/bin/env python3
"""Integrate periodic array refresh with private KS10 MOS arbitration."""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import shutil

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_base", HERE / "p10perf-ks10-rtl-prepare-early-write.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    cpu = destination / "fpga/ks10/cpu"
    for name in ("mos-port", "refresh", "mos-refresh"):
        filename = "p10perf-ks10-" + name + ".sv"
        shutil.copyfile(HERE / "rtl" / filename, cpu / filename)
    (cpu / "p10perf-ks10-mos-port-waveform.sv").unlink()
    p = cpu / "cpu.sv"
    s = p.read_text(encoding="ascii")
    old = "p10perf_ks10_mos_port_waveform uMOS"
    if s.count(old) != 1:
        raise ValueError("unexpected memory port instance")
    s = s.replace(old, "p10perf_ks10_mos_refresh uMOS")
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare: %s\n" % exc)


if __name__ == "__main__":
    main()
