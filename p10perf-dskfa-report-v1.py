#!/usr/bin/env python3
"""Compare one complete, uncalibrated DSKFA finite-loop run with DEC.

Recompute CALC from validated observations instead of trusting the
cached corrected values. Never silently mix fixture revisions, cache
settings or loop footprints. A checkpoint may be inspected explicitly,
but is not a complete result table.
"""
import argparse
import csv
from decimal import Decimal
import hashlib
import importlib.util
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "dskfa", HERE / "p10perf-dskfa-v2.py")
dskfa = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dskfa)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def reference(path):
    raw = path.read_bytes()
    rows = {}
    for row in csv.DictReader(
            (line for line in raw.decode("ascii").splitlines()
             if not line.startswith("#")), delimiter="\t"):
        case = int(row["case"])
        require(case not in rows, "duplicate reference case")
        ns = Decimal(row["dec_us"]) * 1000
        column = Decimal(row["printed_column_us"]) * 1000
        require(ns > 0 and ns == int(ns) and column == int(column),
                "invalid reference timing")
        rows[case] = (row["operation"], int(ns), int(column))
    require(set(rows) == set(range(1, 124)), "incomplete reference")
    return rows, hashlib.sha256(raw).hexdigest()


def compare(extraction, reference_path, summary_path, checkpoint=False):
    _, entries, digest = dskfa.load(extraction)
    ref, ref_digest = reference(reference_path)
    raw = summary_path.read_bytes()
    report = json.loads(raw)
    expected_schemas = ("p10perf-dskfa-checkpoint-v1",) if checkpoint else (
        "p10perf-dskfa-rtl-paged-v8", "p10perf-dskfa-rtl-paged-v9")
    require(report["schema"] in expected_schemas, "unexpected report schema")
    require(report["calibrated"] is False, "not a nominal run")
    require(report["extraction_sha256"] == digest, "extraction mismatch")
    require(report["timex_ac0"] == "265000035054" and
            report["ept_421"] == "255000000000", "fixture mismatch")
    observed = {}
    # Only compare the cache-enabled short layout with the published
    # reference. The original memory configuration is undocumented.
    for row in report["observations"]:
        if row["rtl_cache_enabled"] is False:
            continue
        require(row["rtl_cache_enabled"] is True and
                row["layout"] == "cache_allowed" and
                row["native_t_clock"] is True, "wrong measurement mode")
        address = row["measurement_address"]
        require(address in entries and address not in observed,
                "unknown or repeated measurement")
        entry = entries[address]
        require(row["case"] == entry["case"] and
                row["groups"] == entry["groups_per_loop"]["cache_allowed"],
                "incorrect group metadata")
        ticks = row["fpga_t_samples"]
        require(type(ticks) is int and ticks > 0 and
                ticks == row["phase1_clocks"], "invalid T-clock count")
        require(row["experimental_raw_ns"] == ticks * 150 // row["groups"],
                "raw timing mismatch")
        require(row["refresh_done"] > 0, "missing refresh observation")
        observed[address] = row["experimental_raw_ns"]
    require(observed, "no cache-enabled observations")
    corrected = dskfa.calculate(entries, observed)
    if not checkpoint:
        require(set(observed) == set(entries), "incomplete uniform run")
        require(corrected == report["corrected"]["cache-on"],
                "cached CALC result mismatch")
    results = []
    errors = []
    for row in corrected:
        case = row["case"]
        name, dec, column = ref[case]
        ns = row["corrected_ns"]
        error = None if ns is None else Decimal(ns-dec)*100/dec
        if error is not None:
            errors.append(abs(error))
        results.append((case, name, ns, dec, column, error))
    return results, {
        "observations": len(observed), "measured": len(errors),
        "within_1_5_percent": sum(x <= Decimal("1.5") for x in errors),
        "within_2_percent": sum(x <= 2 for x in errors),
        "within_5_percent": sum(x <= 5 for x in errors),
        "extraction_sha256": digest, "reference_sha256": ref_digest,
        "summary_sha256": hashlib.sha256(raw).hexdigest(),
        "complete": not checkpoint, "calibrated": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("extraction", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("summary", type=Path)
    parser.add_argument("--checkpoint", action="store_true")
    args = parser.parse_args()
    try:
        rows, stats = compare(args.extraction, args.reference, args.summary,
                              args.checkpoint)
        print("# Nominal DSKFA finite-loop comparison; not calibration")
        print("# " + json.dumps(stats, sort_keys=True))
        print("case\toperation\tsim_ns\tdec_ns\tcolumn_ns\terror_pct")
        for case, name, ns, dec, column, error in rows:
            print("%d\t%s\t%s\t%d\t%d\t%s" % (
                case, name, "" if ns is None else ns, dec, column,
                "" if error is None else "%+.3f" % error))
        print(json.dumps(stats, sort_keys=True), file=sys.stderr)
    except (OSError, ValueError, TypeError, KeyError) as exc:
        parser.exit(2, "p10perf-dskfa-report-v1: %s\n" % exc)


if __name__ == "__main__":
    main()
