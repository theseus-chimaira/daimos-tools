#!/usr/bin/env python3
"""Read successful p10run PDP-6 aggregate timing reports.

Counts cover complete outer instruction-start intervals; HALT is excluded.
Logical pulse delays are not physical time. No guest code is executed here.
"""
import argparse
from decimal import Decimal
import json
from pathlib import Path
import re
import sys

# DEC F-61 (February 1964), printed p. 12, table 2 (PDF page 11).
# The source explicitly rules out computing program runtime from these
# class summaries. Preserve the two memory configurations and variable
# transfer cost rather than assigning a single weight to every opcode.
REFERENCE = """class\tfast_us\tslow_us
word_and_halfword_move\t1.9\t4.0
word_and_halfword_immediate\t1.5\t2.7
byte_manipulation\t5.7\t8.0
byte_manipulation_and_increment\t7.2\t8.0
block_transfer\t1.5+0.8*n\t2.4+1.2*n
exchange\t2.8\t4.0
integer_add\t2.7\t4.3
integer_subtract\t2.9\t4.5
integer_multiply\t14.5\t16.1
integer_divide\t23.4\t25.0
floating_add\t5.8\t8.0
floating_subtract\t6.0\t8.2
floating_multiply\t12.4\t14.5
floating_divide\t18.4\t20.5
boolean\t2.7\t4.3
shift_18_bits\t4.7\t5.9
modify_and_test\t2.6\t3.9
arithmetic_compare\t2.7\t4.4
logical_compare\t2.7\t4.4
jump\t1.8\t3.0
basic_io\t3.0\t6.2
augmented_io\t3.8\t7.0
pushdown\t3.1\t6.4
"""

HEADER = re.compile(r"P10PERF_V([123]) ([0-9a-f]{64}) ([0-9]+) ([0-9]+)")
BUCKET = re.compile(r"P10PERF_OP_V1 ([0-7]{3}) ([0-9]+) ([0-9]+)")
MEMORY = re.compile(r"P10PERF_MEM_V2" + r" ([0-9]+)" * 6)
STACK = re.compile(r"P10PERF_STACK_V3 ([0-9]+) ([0-9]+)")
MEMORY_KEYS = ("fast_read", "fast_write", "fast_readwrite",
               "core_read", "core_write", "core_readwrite")
# DEC F-67 (162, 161C), April 1966, table 1-1, pp. 1-4--1-5.
# Type 166 call-to-return times in ns, 10 ft bus, no relocation.
# A read/write request has a read call plus a later 265 ns restart.
# Sum these only as nominal service demand, not as program elapsed time.
MEMORY_REFERENCE = {
    "fast_read": (115, 380),
    "fast_write": (155, 420),
    "fast_readwrite": (115, 645),
    "core_read": (2485, 2750),
    "core_write": (485, 750),
    "core_readwrite": (2485, 3015),
}


def nominal_memory_service(memory):
    return sum(memory[k] * MEMORY_REFERENCE[k][1] for k in MEMORY_KEYS)


STOP = re.compile(r"^P10RUN_STOP_V1 HALT [0-7]{6} ([0-9]+)$", re.M)


def read_report(path):
    text = Path(path).read_text(encoding="utf-8", errors="replace")
    metadata, sep, body = text.partition("========== aap output ==========\n")
    output, diag_sep, diagnostics = body.partition(
        "========== backend diagnostics ==========\n")
    required = ("machine=pdp6", "emulator=aap", "termination=HALT",
                "rc=0", "result=PASS")
    if not sep or not diag_sep or any(
            metadata.splitlines().count(k) != 1 for k in required):
        raise ValueError("not a successful PDP-6 AAP p10run report")
    stops = STOP.findall(output)
    if len(stops) != 1:
        raise ValueError("missing or duplicate HALT record")
    lines = [line for line in diagnostics.splitlines()
             if line.startswith("P10PERF_")]
    if len(lines) < 2 or lines[-1] != "P10PERF_END_V1":
        raise ValueError("missing, incomplete or invalid performance profile")
    match = HEADER.fullmatch(lines[0])
    if not match:
        raise ValueError("invalid performance header")
    version, model, intervals, ticks = match.groups()
    intervals, ticks = int(intervals), int(ticks)
    counts = {}
    memory = None
    buckets = lines[1:-1]
    stack = {}
    if version == "3":
        if not buckets:
            raise ValueError("missing stack profile")
        if buckets[-1] == "P10PERF_STACK_V3 unavailable":
            stack = {"stack_status": "unavailable"}
        else:
            match = STACK.fullmatch(buckets[-1])
            if not match:
                raise ValueError("invalid stack profile")
            capacity, peak = map(int, match.groups())
            if not 0 < capacity <= 0o400000 or peak > capacity:
                raise ValueError("invalid stack bounds")
            stack = {"stack_status": "measured",
                     "stack_capacity_words": capacity, "peak_stack_words": peak}
        buckets = buckets[:-1]
    if version in ("2", "3"):
        if not buckets or not MEMORY.fullmatch(buckets[-1]):
            raise ValueError("missing memory request counters")
        memory = dict(zip(MEMORY_KEYS,
                          map(int, MEMORY.fullmatch(buckets[-1]).groups())))
        buckets = buckets[:-1]
        if (not intervals and any(memory.values())) or any(
                n > ticks for n in memory.values()):
            raise ValueError("inconsistent memory request counts")
    for line in buckets:
        match = BUCKET.fullmatch(line)
        if not match:
            raise ValueError("invalid performance bucket")
        op, count, cost = match.groups()
        count, cost = int(count), int(cost)
        if op in counts or count <= 0 or cost < count:
            raise ValueError("invalid or duplicate opcode bucket")
        counts[op] = {"intervals": count, "ticks": cost}
    if (sum(v["intervals"] for v in counts.values()) != intervals or
            sum(v["ticks"] for v in counts.values()) != ticks or
            intervals >= int(stops[0])):
        raise ValueError("inconsistent profile totals")
    return {"schema": "p10perf-aap-v" + version, "model": model,
            "intervals": intervals, "ticks": ticks, "opcodes": counts,
            "dispatches_including_halt_and_xct": int(stops[0]),
            "terminal_instruction_excluded": True,
            **stack,
            **({"memory_requests": memory,
                "nominal_memory_service_ns": nominal_memory_service(memory),
                "memory_reference": "DEC-F67-162-161C-196604-table1-1"}
               if memory is not None else {})}


def report(profile):
    print("Completed outer intervals: %d" % profile["intervals"])
    print("Logical pulse-delay ticks: %d (not physical time)" % profile["ticks"])
    print("Opcode   Intervals       Ticks")
    for op, row in sorted(profile["opcodes"].items(),
                          key=lambda x: (-x[1]["ticks"], x[0])):
        print("%s %13d %11d" % (op, row["intervals"], row["ticks"]))
    if "memory_requests" in profile:
        print("Memory request pulses (not physical memory-cycle time):")
        for key in MEMORY_KEYS:
            print("  %-16s %d" % (key, profile["memory_requests"][key]))
        print("Nominal Type 166 memory service demand: %d ns" %
              profile["nominal_memory_service_ns"])
        print("Reference only: 10 ft bus, no relocation or contention; "
              "not elapsed program time.")
    if profile.get("stack_status") == "measured":
        print("Observed AC17 stack high-water: %d / %d reserved words" %
              (profile["peak_stack_words"], profile["stack_capacity_words"]))
    elif "stack_status" in profile:
        print("AC17 stack high-water: unavailable (unrecognized or invalid ABI stack)")
    print("Terminal instruction excluded; XCT charged to outer instruction.")


def compare(old, new, threshold):
    if old["model"] != new["model"]:
        raise ValueError("different model identifiers")
    if old["ticks"] <= 0:
        raise ValueError("baseline contains no complete intervals")
    print("Completed intervals: %d -> %d" %
          (old["intervals"], new["intervals"]))
    delta = Decimal(new["ticks"] - old["ticks"]) * 100 / old["ticks"]
    print("Logical ticks: %d -> %d (%+.4f%%)" %
          (old["ticks"], new["ticks"], delta))
    if "memory_requests" in old and "memory_requests" in new:
        for key in MEMORY_KEYS:
            print("%s requests: %d -> %d" %
                  (key, old["memory_requests"][key],
                   new["memory_requests"][key]))
        print("Nominal memory service demand (ns, not elapsed time): %d -> %d" %
              (old["nominal_memory_service_ns"],
               new["nominal_memory_service_ns"]))
    if old.get("stack_status") == new.get("stack_status") == "measured":
        print("Observed peak stack words: %d -> %d" %
              (old["peak_stack_words"], new["peak_stack_words"]))
    # The caller asserts workload/oracle equivalence. Equal timing passes.
    return int(delta > threshold)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    view = sub.add_parser("report")
    view.add_argument("report")
    view.add_argument("--json", action="store_true")
    diff = sub.add_parser("compare")
    diff.add_argument("baseline")
    diff.add_argument("candidate")
    diff.add_argument("--same-workload", action="store_true",
                      help="assert independently checked equivalent workloads")
    diff.add_argument("--max-regression-pct", type=Decimal, default=Decimal(0))
    sub.add_parser("reference", help="DEC F-61 timing class TSV, not a runtime model")
    sub.add_parser("memory-reference",
                   help="DEC F-67 Type 162/161C memory access times (ns)")
    args = parser.parse_args()
    try:
        if args.command == "reference":
            sys.stdout.write(REFERENCE)
            return 0
        if args.command == "memory-reference":
            print("request\tmemory_response_ns\ttype166_service_ns")
            for key, values in MEMORY_REFERENCE.items():
                print("%s\t%d\t%d" % (key, *values))
            return 0
        if args.command == "report":
            value = read_report(args.report)
            if args.json:
                print(json.dumps(value, indent=2, sort_keys=True))
            else:
                report(value)
            return 0
        if not args.same_workload:
            raise ValueError("comparison requires --same-workload")
        if not args.max_regression_pct.is_finite() or args.max_regression_pct < 0:
            raise ValueError("invalid regression threshold")
        return compare(read_report(args.baseline), read_report(args.candidate),
                       args.max_regression_pct)
    except (OSError, ValueError) as exc:
        parser.exit(2, "p10perf: %s\n" % exc)


if __name__ == "__main__":
    sys.exit(main())
