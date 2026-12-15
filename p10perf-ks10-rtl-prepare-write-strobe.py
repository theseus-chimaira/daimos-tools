#!/usr/bin/env python3
"""Private KS10 write data timing experiment.

A memory write may reserve the port before its data phase. The data
phase cannot occur during the encoded microinstruction timing stretch.
No change to the provisional array recovery parameter.
"""
import argparse
import importlib.util
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_base", HERE / "p10perf-ks10-rtl-prepare-io-timing.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    p = destination / "fpga/ks10/cpu/cpu.sv"
    s = p.read_text(encoding="ascii")
    old = ".write_ready(adapter_wait),"
    if s.count(old) != 1:
        raise ValueError("unexpected MOS write data phase")
    # TM-002 5.6.1/5.6.2: transmit DP with the second processor
    # cycle. Do not feed clkenEX back into ACK: the adapter's
    # consumption stall depends on ACK. The independent TIME
    # stretch is the relevant prerequisite for this experiment.
    s = s.replace(old, ".write_ready(adapter_wait & !ksWAIT),")
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-write-strobe: %s\n" % exc)


if __name__ == "__main__":
    main()
