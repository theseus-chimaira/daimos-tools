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

HEADER = re.compile(r"P10PERF_V1 ([0-9a-f]{64}) ([0-9]+) ([0-9]+)")
BUCKET = re.compile(r"P10PERF_OP_V1 ([0-7]{3}) ([0-9]+) ([0-9]+)")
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
    model, intervals, ticks = match.groups()
    intervals, ticks = int(intervals), int(ticks)
    counts = {}
    for line in lines[1:-1]:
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
    return {"schema": "p10perf-aap-v1", "model": model,
            "intervals": intervals, "ticks": ticks, "opcodes": counts,
            "dispatches_including_halt_and_xct": int(stops[0]),
            "terminal_instruction_excluded": True}


def report(profile):
    print("Completed outer intervals: %d" % profile["intervals"])
    print("Logical pulse-delay ticks: %d (not physical time)" % profile["ticks"])
    print("Opcode   Intervals       Ticks")
    for op, row in sorted(profile["opcodes"].items(),
                          key=lambda x: (-x[1]["ticks"], x[0])):
        print("%s %13d %11d" % (op, row["intervals"], row["ticks"]))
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
    args = parser.parse_args()
    try:
        if args.command == "reference":
            sys.stdout.write(REFERENCE)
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
