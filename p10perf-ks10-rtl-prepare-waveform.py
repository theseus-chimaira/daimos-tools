#!/usr/bin/env python3
"""Private KS10 waveform-based MOS port experiment."""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import shutil

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_base", HERE / "p10perf-ks10-rtl-prepare-write-strobe.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    cpu = destination / "fpga/ks10/cpu"
    old = cpu / "p10perf-ks10-mos-port-split-write.sv"
    new = "p10perf-ks10-mos-port-waveform.sv"
    shutil.copyfile(HERE / "rtl" / new, cpu / new)
    old.unlink()
    p = cpu / "cpu.sv"
    s = p.read_text(encoding="ascii")
    old = "p10perf_ks10_mos_port_split_write uMOS"
    if s.count(old) != 1:
        raise ValueError("unexpected MOS port instance")
    s = s.replace(old, "p10perf_ks10_mos_port_waveform uMOS")
    # Extra event outputs are available for the testbench.
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-waveform: %s\n" % exc)


if __name__ == "__main__":
    main()
