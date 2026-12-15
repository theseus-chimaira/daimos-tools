#!/usr/bin/env python3
"""Private native-T-clock KS10 read timing experiment, not calibration."""
import argparse
import importlib.util
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "prepare_base", HERE / "p10perf-ks10-rtl-prepare-local-write-test.py")
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)


def prepare(source, destination):
    base.prepare(source, destination)
    cpu = destination / "fpga/ks10/cpu"
    replace = base.base.replace_once
    module = "p10perf-ks10-mos-port-read.sv"
    shutil.copyfile(HERE / "rtl" / module, cpu / module)
    p = cpu / "cpu.sv"
    s = p.read_text(encoding="ascii")
    s = replace(s, "wire adapter_stall, cache_accept, memory_complete, cache_fill, memory_rejected;",
                """wire adapter_stall, cache_accept, memory_complete, cache_fill, memory_rejected;
   wire adapter_request, adapter_ack, mos_grant, mos_busy, mos_request, mos_ack;
   wire mos_io = `busIO(cpuBUS.busADDRO);
   assign cpuBUS.busREQO = mos_io ? adapter_request : mos_request;
   assign adapter_ack = mos_io ? cpuBUS.busACKI : mos_ack;
   p10perf_ks10_mos_port_read uMOS (
       .clk(clkT[1]), .reset(rst), .abort_cycle(pageFAIL | nxmERR),
       .request(adapter_request & !mos_io), .write_cycle(`busWRITE(cpuBUS.busADDRO)),
       .corrected(1'b0), .backing_ack(cpuBUS.busACKI),
       .backing_request(mos_request), .ack(mos_ack),
       .grant(mos_grant), .busy(mos_busy));""")
    s = replace(s, ".memory_ack(cpuBUS.busACKI), .nxm(nxmERR),",
                ".memory_ack(adapter_ack), .nxm(nxmERR),")
    s = replace(s, ".request(cpuBUS.busREQO), .address(cpuBUS.busADDRO),",
                ".request(adapter_request), .address(cpuBUS.busADDRO),")
    # Keep NXM monitoring on the actual backing-store response, not the
    # modeled internal latency. Only the adapter's consumption stall
    # participates in the CPU wait (console I/O retains its original wait).
    s = replace(s, ".busWAIT          (memWAIT | ioWAIT | adapter_stall),",
                ".busWAIT          (ioWAIT | adapter_stall),")
    p.write_text(s, encoding="ascii")
    p = cpu / "timing.v"
    s = p.read_text(encoding="ascii")
    s = replace(s, "wire [0:31] tclkINC =", "wire [0:32] tclkINC =")
    s = replace(s, "{1'b0, tclkACCUM} + {1'b0, tclkINC}",
                "{1'b0, tclkACCUM} + tclkINC")
    s = replace(s, "(uSHORT | mSHORT);", "uSHORT;")
    p.write_text(s, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        prepare(args.source.resolve(), args.destination.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(2, "p10perf-ks10-rtl-prepare-mos-read: %s\n" % exc)


if __name__ == "__main__":
    main()
