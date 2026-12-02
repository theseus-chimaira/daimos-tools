#!/usr/bin/env python3
"""Prepare a private KS10FPGA CPU source tree with the NICOND state fix.

The original checkout and installed emulators are never modified.
The cache module is not yet attached to the CPU in this revision.
"""
import argparse
from pathlib import Path
import shutil
import subprocess

REVISION = "38fed42bc5022ee71c938351676807a2800fe7d2"


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("unexpected upstream source: " + old)
    return text.replace(old, new)


def prepare(source, destination, module):
    if destination.exists():
        raise ValueError("destination already exists")
    revision = subprocess.check_output(
        ["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    if revision != REVISION:
        raise ValueError("unverified KS10FPGA revision " + revision)
    dirty = subprocess.check_output(
        ["git", "-C", str(source), "status", "--porcelain", "--untracked-files=all",
         "--", "fpga/ks10/cpu", "fpga/ks10/ks10bus.sv", "microcode/V130R1"],
        text=True)
    if dirty:
        raise ValueError("upstream CPU or microcode is modified")
    src = source / "fpga/ks10"
    cpu = destination / "fpga/ks10/cpu"
    # Check patch applicability before creating the destination.
    c = (src / "cpu/cpu.sv").read_text(encoding="ascii")
    v = (src / "cpu/vma.v").read_text(encoding="ascii")
    c = replace_once(c, "wire  memory_cycle = 0;      // FIXME",
                     "wire memory_cycle;")
    old = ".vmaREG           (vmaREG),\n      .vmaLOAD          (vmaLOAD)"
    c = replace_once(c, old, old + ",\n      .memory_cycle     (memory_cycle)")
    old = "output reg           vmaLOAD      // VMA load"
    v = replace_once(v, old, "output reg           vmaLOAD,     // VMA load\n"
                     "      output wire          memory_cycle // Pending memory cycle")
    v = replace_once(v, "\nendmodule", """
   // AREAD may start a prefetch of the saved PC VMA. Retain the
   // cycle until the following memory wait, not merely bus ACK.
   wire start_cycle = memEN & (readEN | writeEN);
   wire wait_cycle = (`cromMEM_CYCLE & `cromMEM_WAIT) |
                     (`cromSPEC_EN_10 & (`cromSPEC_SEL == `cromSPEC_SEL_MEMWAIT));
   wire abort_cycle = pageFAIL |
                      (`cromSPEC_EN_20 & (`cromSPEC_SEL == `cromSPEC_SEL_MEMCLR));
   p10perf_ks10_memcycle_v1 uMEMCYCLE(
      .clk(clk), .reset(rst), .enable(clken),
      .start_cycle(start_cycle), .wait_cycle(wait_cycle),
      .abort_cycle(abort_cycle), .pending(memory_cycle));

endmodule""")
    if not module.is_file():
        raise ValueError("missing memory-cycle module")
    # Exclusive destination; never remove a preexisting tree.
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copytree(src / "cpu", cpu)
    shutil.copyfile(src / "ks10bus.sv", cpu.parent / "ks10bus.sv")
    shutil.copytree(source / "microcode/V130R1",
                    destination / "microcode/V130R1")
    shutil.copyfile(module, cpu / module.name)
    (cpu / "cpu.sv").write_text(c, encoding="ascii")
    (cpu / "vma.v").write_text(v, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--module", type=Path,
                        default=Path(__file__).resolve().parent /
                        "rtl-v1/p10perf-ks10-memcycle-v1.sv")
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve(),
                args.module.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-v1: %s\n" % exc)


if __name__ == "__main__":
    main()
