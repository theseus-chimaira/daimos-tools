#!/usr/bin/env python3
"""Prepare a private KS10FPGA CPU with an cache/bus adapter with local write permission tests."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_base", HERE / "p10perf-ks10-rtl-prepare-memcycle.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination, HERE / "rtl/p10perf-ks10-memcycle.sv")
    cpu = destination / "fpga/ks10/cpu"
    for name in ("p10perf-ks10-cache.sv", "p10perf-ks10-transfer-local-test.sv", "p10perf-ks10-memory-local-test.sv", "p10perf-ks10-cpu-memory-local-test.sv"):
        shutil.copyfile(HERE / "rtl" / name, cpu / name)
    p = cpu / "vma.v"
    v = p.read_text(encoding="ascii")
    v = base.replace_once(v, "output wire          memory_cycle // Pending memory cycle",
                          "output wire          memory_cycle, // Pending memory cycle\n"
                          "      output reg           cycle_loaded,\n"
                          "      output wire          cycle_update")
    v = base.replace_once(v, "\nendmodule", """
   assign cycle_update = memEN;

   always @(posedge clk)
       if (rst)
           cycle_loaded <= 0;
       else
           cycle_loaded <= clken & memEN & !pageFAIL;

endmodule""")
    p.write_text(v, encoding="ascii")
    p = cpu / "cpu.sv"
    c = p.read_text(encoding="ascii")
    c = base.replace_once(c, '`include "bus.vh"',
                          '`include "bus.vh"\n`include "vma.vh"')
    c = base.replace_once(c, "wire memory_cycle;",
                          "wire memory_cycle;\n   wire cycle_loaded, cycle_update;")
    c = base.replace_once(c, ".memory_cycle     (memory_cycle)\n",
                          ".memory_cycle     (memory_cycle),\n"
                          "      .cycle_loaded     (cycle_loaded),\n"
                          "      .cycle_update     (cycle_update)\n")
    c = base.replace_once(c, "   BUS uBUS (", """   wire raw_request;
   wire [0:35] raw_address;
   wire [0:35] adapter_data;
   wire adapter_stall, cache_accept, memory_complete, cache_fill, memory_rejected;
   BUS uBUS (""")
    c = base.replace_once(c, ".cpuADDRO         (cpuBUS.busADDRO),\n      .cpuREQO          (cpuBUS.busREQO)\n   );",
                          ".cpuADDRO         (raw_address),\n      .cpuREQO          (raw_request)\n   );")
    c = base.replace_once(c, "   wire [0:35] cpuDATAI =",
                          """   // Actual wait/abort events, rather than a held bus ACK.
   wire adapter_wait = (`cromMEM_CYCLE & `cromMEM_WAIT) |
                       (`cromSPEC_EN_10 & (`cromSPEC_SEL == `cromSPEC_SEL_MEMWAIT));
   wire adapter_clear = `cromSPEC_EN_20 & (`cromSPEC_SEL == `cromSPEC_SEL_MEMCLR);
   wire adapter_sweep = `cromSPEC_EN_20 & (`cromSPEC_SEL == `cromSPEC_SEL_CLRCACHE);
   p10perf_ks10_cpu_memory_local_test uHISTMEM (
      .clk(clkT[1]), .reset(rst), .cycle_loaded(cycle_loaded),
      .consume_cycle(clkenEX & (adapter_wait | cycle_update)),
      .abort_cycle(pageFAIL | (clkenEX & adapter_clear)),
      .wait_cycle(adapter_wait), .raw_request(raw_request),
      .vma(vmaREG), .bus_address(raw_address), .page_flags(pageFLAGS),
      .paging_enabled(`flagPAGEEN(aprFLAGS)), .cache_enabled(cslCACHEEN),
      .write_data(cpuBUS.busDATAO), .memory_data(cpuBUS.busDATAI),
      .memory_ack(cpuBUS.busACKI), .nxm(nxmERR),
      .sweep(clkenEX & adapter_sweep), .sweep_offset(dp[28:35]),
      .request(cpuBUS.busREQO), .address(cpuBUS.busADDRO), .data(adapter_data),
      .stall(adapter_stall), .cache_accept(cache_accept),
      .memory_complete(memory_complete), .cache_fill(cache_fill),
      .rejected(memory_rejected));

   wire [0:35] cpuDATAI =""")
    c = base.replace_once(c, "? ioDATA : cpuBUS.busDATAI;", "? ioDATA : adapter_data;")
    c = base.replace_once(c, ".busWAIT          (memWAIT | ioWAIT),",
                          ".busWAIT          (memWAIT | ioWAIT | adapter_stall),")
    p.write_text(c, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-local-write-test: %s\n" % exc)


if __name__ == "__main__":
    main()
