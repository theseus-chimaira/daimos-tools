#!/usr/bin/env python3
"""Prepare the private KS10 with split MOS write command/data phases."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_v4", HERE / "p10perf-ks10-rtl-prepare-v4.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    cpu = destination / "fpga/ks10/cpu"
    replace = base.base.base.replace_once
    for kind in ("transfer", "memory", "cpu-memory"):
        old = cpu / ("p10perf-ks10-" + kind + "-v2.sv")
        new = "p10perf-ks10-" + kind + "-v3.sv"
        shutil.copyfile(HERE / "rtl-v1" / new, cpu / new)
        old.unlink()
    module = "p10perf-ks10-mos-port-v2.sv"
    shutil.copyfile(HERE / "rtl-v1" / module, cpu / module)
    (cpu / "p10perf-ks10-mos-port-v1.sv").unlink()
    p = cpu / "cpu.sv"
    s = p.read_text(encoding="ascii")
    s = replace(s, "p10perf_ks10_cpu_memory_v2 uHISTMEM",
                "p10perf_ks10_cpu_memory_v3 uHISTMEM")
    s = replace(s, "p10perf_ks10_mos_port_v1 uMOS",
                "p10perf_ks10_mos_port_v2 uMOS")
    s = replace(s, ".corrected(1'b0), .backing_ack(cpuBUS.busACKI),",
                ".write_ready(adapter_wait),\n"
                "       .corrected(1'b0), .backing_ack(cpuBUS.busACKI),")
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-v5: %s\n" % exc)


if __name__ == "__main__":
    main()
