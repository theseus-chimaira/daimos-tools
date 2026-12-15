#!/usr/bin/env python3
"""Private KS10 ordinary-I/O microinstruction timing experiment.

Keep the upstream console and interrupt-vector timing exceptions.
Do not install this candidate as a production CPU configuration.
"""
import argparse
import importlib.util
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_base", HERE / "p10perf-ks10-rtl-prepare-split-write.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    p = destination / "fpga/ks10/cpu/cpu.sv"
    s = p.read_text(encoding="ascii")
    old = '.ksINH            (`busIO(cpuBUS.busADDRO)),'
    if s.count(old) != 1:
        raise ValueError("unexpected upstream I/O timing connection")
    # DEC TM-002 section 5.2.2: ordinary microinstructions respect
    # their encoded T field even during I/O. The existing FPGA WRU,
    # vector and console handshakes have not been independently
    # verified with stretching, so leave those paths unchanged.
    s = s.replace(old, '''.ksINH            (`busIO(cpuBUS.busADDRO) &&
                          ((`busDEV(cpuBUS.busADDRO) == 0) ||
                           `busWRU(cpuBUS.busADDRO) ||
                           `busVECT(cpuBUS.busADDRO))),''')
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-io-timing: %s\n" % exc)


if __name__ == "__main__":
    main()
