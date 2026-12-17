#!/usr/bin/env python3
"""Read successful p10run PDP-6, KA10, KI10 and KS10 aggregate timing reports.

Counts cover complete outer instruction-start intervals; HALT is excluded.
Logical pulse delays are not physical time. No guest code is executed here.
"""
import argparse
import csv
import hashlib
import io
from decimal import Decimal
import json
from pathlib import Path
import re
import sys

# Reference data is separate from the dynamic AAP report model.
# The same directory layout is used by source and staged installs.
REFERENCE_MACHINES = ("pdp6", "ka10", "ki10", "kl10", "ks10")


# Supplementary datasets keep distinct historical configurations separate.
REFERENCE_DATASETS = {
    ("pdp6", "instructions"): "pdp6-instructions",
    ("pdp6", "traps"): "pdp6-traps",
    ("pdp6", "faults"): "pdp6-faults",
    ("pdp6", "pi"): "pdp6-pi",
    ("pdp6", "pi-sequences"): "pdp6-pi-sequences",
    ("pdp6", "pi-user"): "pdp6-pi-user",
    ("pdp6", "pi-devices"): "pdp6-pi-devices",
    ("pdp6", "pi-transfers"): "pdp6-pi-transfers",
    ("pdp6", "pi-block"): "pdp6-pi-block",
    ("pdp6", "io"): "pdp6-io",
    ("pdp6", "io-traps"): "pdp6-io-traps",
    ("pdp6", "io-user"): "pdp6-io-user",
    ("pdp6", "io-attached-traps"): "pdp6-io-attached-traps",
    ("pdp6", "pi-contention"): "pdp6-pi-contention",
    ("kl10", "dfkfb"): "kl10-dfkfb",
    ("kl10", "zotz"): "kl10b-zotz",
}


def reference_text(machine, dataset="default"):
    if machine not in REFERENCE_MACHINES:
        raise ValueError("unsupported reference machine")
    if dataset == "default":
        filename = machine
    else:
        filename = REFERENCE_DATASETS.get((machine, dataset))
        if filename is None:
            raise ValueError("dataset %s is unavailable for %s" % (dataset, machine))
    here = Path(__file__).resolve().parent
    name = "p10perf-reference"
    directory = here / name
    if not directory.is_dir():
        directory = here.parent / "share" / "daimos-tools" / name
    return (directory / (filename + ".tsv")).read_text(encoding="ascii")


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
    metadata_lines = text.split("\n========== ", 1)[0].splitlines()
    if "machine=ka10" in metadata_lines:
        if any(line in metadata_lines for line in
               ("emulator=ka10-rtl", "emulator=ka10-rtl-ma10",
                "emulator=ka10-rtl-161c")):
            return read_ka10_rtl_report(text)
        return read_ka10_report(text)
    if "machine=ki10" in metadata_lines:
        return read_ki10_report(text)
    if "machine=kl10" in metadata_lines:
        return read_kl10_report(text)
    if "machine=ks10" in metadata_lines:
        if ("emulator=ks10-rtl" in metadata_lines or
                re.search(r"^P10PERF_KS_RTL_V1 ", text, re.M)):
            return read_ks10_rtl_report(text)
        return read_ks10_report(text)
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


def read_ka10_rtl_report(text):
    """Read ordinary completed RTL intervals, not a physical clock oracle.

    The native batch adapter already validates each execution. Recheck
    the archived boundary/count identities and MA10 grant aggregates.
    PI, UUO and fetch faults have different boundaries and remain outside
    this optimization comparison domain.
    """
    header = text.split("\n========== ", 1)[0].splitlines()
    emulators = [line.split("=", 1)[1] for line in header
                 if line.startswith("emulator=")]
    if len(emulators) != 1 or emulators[0] not in (
            "ka10-rtl", "ka10-rtl-ma10", "ka10-rtl-161c"):
        raise ValueError("invalid KA10 RTL backend")
    emulator = emulators[0]
    metadata, sep, body = text.partition("========== " + emulator + " output ==========\n")
    output, diag_sep, diagnostics = body.partition("========== backend diagnostics ==========\n")
    if not sep or not diag_sep or any(metadata.splitlines().count(k) != 1 for k in
            ("machine=ka10", "emulator="+emulator, "termination=HALT", "rc=0", "result=PASS")):
        raise ValueError("not a successful KA10 RTL report")
    stops = STOP.findall(output)
    if len(stops) != 1:
        raise ValueError("missing or duplicate RTL HALT")
    lines = [line for line in diagnostics.splitlines() if line.startswith("KA10_RTL_")]
    if not lines:
        raise ValueError("missing RTL profile")
    model = re.fullmatch(r"KA10_RTL_MODEL ([0-9a-f]{64}) (MA10-EXPERIMENTAL|161C) 20ns", lines[0])
    if not model:
        raise ValueError("invalid RTL model identity")
    memory = "ma10" if model[2] == "MA10-EXPERIMENTAL" else "161c"
    if emulator != "ka10-rtl" and emulator != "ka10-rtl-"+memory:
        raise ValueError("wrong RTL memory model")
    tag = "KA10_RTL_MA10_EXPERIMENTAL" if memory == "ma10" else "KA10_RTL_161C"
    counts, grants = {}, {}
    total = grant_total = None
    for line in lines[1:]:
        row = re.fullmatch(r"KA10_RTL_INTERVAL [0-7]{6} ([0-7]{3}) ([0-9]+)", line)
        if row:
            if total is not None or int(row[2]) <= 0:
                raise ValueError("invalid RTL interval")
            bucket = counts.setdefault(row[1], {"intervals": 0, "ticks": 0})
            bucket["intervals"] += 1
            bucket["ticks"] += int(row[2])
            continue
        row = re.fullmatch(tag + r" ([0-9]+) ([0-9]+)", line)
        if row and total is None:
            total = tuple(map(int, row.groups()))
            continue
        row = re.fullmatch(r"KA10_RTL_FETCH_TOTAL ([0-9]+) ([0-9]+)", line)
        if memory == "ma10" and row and total is not None and grant_total is None:
            grant_total = tuple(map(int, row.groups()))
            continue
        row = re.fullmatch(r"KA10_RTL_FETCH_OP ([0-7]{3}) ([0-9]+) ([0-9]+)", line)
        if (memory == "ma10" and row and grant_total is not None and
                row[1] not in grants and 0 < int(row[2]) <= int(row[3])):
            grants[row[1]] = {"intervals": int(row[2]), "ticks": int(row[3])}
            continue
        raise ValueError("unsupported or malformed ordinary RTL profile record")
    intervals = sum(row["intervals"] for row in counts.values())
    ticks = sum(row["ticks"] for row in counts.values())
    if not intervals or total != (intervals, ticks) or intervals != int(stops[0])-1:
        raise ValueError("inconsistent RTL interval totals")
    if memory == "ma10" and (grant_total is None or
            {op: row["intervals"] for op, row in grants.items()} !=
            {op: row["intervals"] for op, row in counts.items()} or
            grant_total != (intervals, sum(row["ticks"] for row in grants.values()))):
        raise ValueError("inconsistent RTL fetch totals")
    # Keep both models on the same IT0 boundary. Grant-to-grant totals
    # are not substituted for IT0 ticks or mixed with 161C measurements.
    return {"schema": "p10perf-ka10-rtl-it0-"+memory, "model": model[1],
            "intervals": intervals, "ticks": ticks, "opcodes": counts,
            "complete": True, "terminal_instruction_excluded": True}


def read_ka10_report(text):
    """Read the bounded PCjs nominal-cost profile; never fill unknown costs."""
    metadata, sep, body = text.partition("========== pcjs output ==========\n")
    output, diag_sep, diagnostics = body.partition(
        "========== backend diagnostics ==========\n")
    required = ("machine=ka10", "emulator=pcjs", "termination=HALT",
                "rc=0", "result=PASS")
    if not sep or not diag_sep or any(
            metadata.splitlines().count(k) != 1 for k in required):
        raise ValueError("not a successful KA10 PCjs p10run report")
    stops = STOP.findall(output)
    if len(stops) != 1:
        raise ValueError("missing or duplicate HALT record")
    lines = [line for line in diagnostics.splitlines()
             if line.startswith("P10PERF_")]
    if len(lines) < 2 or lines[-1] not in ("P10PERF_KA_END_V1", "P10PERF_KA_END_V2"):
        raise ValueError("missing or unavailable KA10 profile")
    version = lines[-1][-1]
    header = re.fullmatch(r"P10PERF_KA_V" + version + r" ([0-9a-f]{64})" +
                          r" ([0-9]+)" * (4 if version == "1" else 6), lines[0])
    if not header:
        raise ValueError("invalid KA10 profile header")
    model, *values = header.groups()
    total, known, ns, extra = map(int, values[:4])
    byte_extra, blt_extra = map(int, values[4:]) if version == "2" else (0, 0)
    if byte_extra + blt_extra > extra:
        raise ValueError("invalid KA10 extra-step totals")
    counts = {}
    for line in lines[1:-1]:
        row = re.fullmatch(r"P10PERF_KA_OP_V" + version + r" ([0-7]{3})" +
                           r" ([0-9]+)" * 3, line)
        if not row:
            raise ValueError("invalid KA10 opcode record")
        op, *values = row.groups()
        count, priced, cost = map(int, values)
        if (op in counts or not count or priced > count or
                cost < priced or (not priced and cost)):
            raise ValueError("invalid KA10 opcode totals")
        counts[op] = {"intervals": count, "priced_intervals": priced,
                      "nominal_ns": cost}
    if version == "2" and (
            byte_extra != sum(counts.get(op, {}).get("intervals", 0)
                              for op in ("134", "135", "136", "137")) or
            (blt_extra and "251" not in counts)):
        raise ValueError("inconsistent KA10 multi-phase step totals")
    if (sum(v["intervals"] for v in counts.values()) != total or
            sum(v["priced_intervals"] for v in counts.values()) != known or
            sum(v["nominal_ns"] for v in counts.values()) != ns or
            total + extra + 1 != int(stops[0])):
        raise ValueError("inconsistent KA10 profile totals")
    return {"schema": "p10perf-ka10-v" + version, "model": model,
            "configuration": "DEC-1968-exec-single-1us-core-fast-AC",
            "intervals": total, "priced_intervals": known,
            "unpriced_intervals": total - known, "nominal_ns": ns,
            "indirect_decode_steps": extra - byte_extra - blt_extra,
            **({"byte_phase_steps": byte_extra, "blt_repeat_steps": blt_extra,
                "backend_extra_steps": extra} if version == "2" else {}),
            "complete": total == known,
            "opcodes": counts, "terminal_instruction_excluded": True}


def read_ki10_report(text):
    """Read nominal execution and residual-fetch intervals, not a clock."""
    metadata, sep, body = text.partition("========== pdp10-js output ==========\n")
    output, diag_sep, diagnostics = body.partition(
        "========== backend diagnostics ==========\n")
    required = ("machine=ki10", "emulator=pdp10-js", "termination=HALT",
                "rc=0", "result=PASS")
    if not sep or not diag_sep or any(
            metadata.splitlines().count(k) != 1 for k in required):
        raise ValueError("not a successful KI10 pdp10-js p10run report")
    stops = STOP.findall(output)
    if len(stops) != 1:
        raise ValueError("missing or duplicate HALT record")
    lines = [line for line in diagnostics.splitlines()
             if line.startswith("P10PERF_")]
    if len(lines) < 2 or lines[-1] != "P10PERF_KI_END_V1":
        raise ValueError("missing or unavailable KI10 profile")
    header = re.fullmatch(r"P10PERF_KI_V1 ([0-9a-f]{64})" +
                          r" ([0-9]+)" * 6, lines[0])
    if not header:
        raise ValueError("invalid KI10 profile header")
    model, *values = header.groups()
    total, known, lo, hi, fetch_lo, fetch_hi = map(int, values)
    counts = {}
    for line in lines[1:-1]:
        row = re.fullmatch(r"P10PERF_KI_OP_V1 ([0-7]{3})" +
                           r" ([0-9]+)" * 4, line)
        if not row:
            raise ValueError("invalid KI10 opcode record")
        op, *values = row.groups()
        count, priced, lower, upper = map(int, values)
        if (op in counts or not count or priced > count or
                lower < priced or upper < lower or (not priced and upper)):
            raise ValueError("invalid KI10 opcode totals")
        counts[op] = {"intervals": count, "priced_intervals": priced,
                      "execution_ns_min": lower, "execution_ns_max": upper}
    if (sum(v["intervals"] for v in counts.values()) != total or
            sum(v["priced_intervals"] for v in counts.values()) != known or
            sum(v["execution_ns_min"] for v in counts.values()) != lo or
            sum(v["execution_ns_max"] for v in counts.values()) != hi or
            total + 1 != int(stops[0]) or
            not (890 * bool(total) <= fetch_lo <= fetch_hi <= total * 890)):
        raise ValueError("inconsistent KI10 profile totals")
    return {"schema": "p10perf-ki10-v1", "model": model,
            "configuration": "DEC-1982-ME10-MF10-conflict-free-core",
            "intervals": total, "priced_intervals": known,
            "unpriced_intervals": total - known, "complete": total == known,
            "execution_ns_min": lo, "execution_ns_max": hi,
            "fetch_ns_min": fetch_lo, "fetch_ns_max": fetch_hi,
            **({"nominal_ns_min": lo + fetch_lo,
                "nominal_ns_max": hi + fetch_hi} if total == known else {}),
            "opcodes": counts, "terminal_instruction_excluded": True}


def read_ks10_rtl_report(text):
    """Aggregate actual T clocks in the restricted KS10 RTL model."""
    meta = text.split("\n========== ", 1)[0].splitlines()
    # Accept earlier development sweeps only with an explicit RTL
    # adapter override, never a normal KLH10 class profile.
    emulator = "ks10-rtl" if "emulator=ks10-rtl" in meta else "klh10"
    backends = [s[8:] for s in meta if s.startswith("backend=")]
    if (len(backends) != 1 or Path(backends[0]).name not in
            ("p10perf-ks10-rtl-batch", "p10perf-ks10-rtl-batch.py")):
        raise ValueError("missing explicit KS10 RTL backend provenance")
    metadata, sep, body = text.partition("========== %s output ==========\n" % emulator)
    output, diag_sep, diagnostics = body.partition(
        "========== backend diagnostics ==========\n")
    required = ("machine=ks10", "emulator="+emulator, "termination=HALT",
                "rc=0", "result=PASS")
    if not sep or not diag_sep or any(metadata.splitlines().count(k)!=1 for k in required):
        raise ValueError("not a successful KS10 RTL p10run report")
    stops = STOP.findall(output)
    lines = [s for s in diagnostics.splitlines() if s.startswith("P10PERF_")]
    if len(stops)!=1 or len(lines)<2 or lines[-1]!="P10PERF_KS_RTL_END_V1":
        raise ValueError("missing or incomplete KS10 RTL report")
    header = re.fullmatch(r"P10PERF_KS_RTL_V1 ([a-f0-9]{64})"+r" ([0-9]+)"*4,lines[0])
    if not header:
        raise ValueError("invalid KS10 RTL header")
    model = header[1]
    total,ticks,hits,traps = map(int,header.groups()[1:])
    counts = {}
    for line in lines[1:-1]:
        row = re.fullmatch(r"P10PERF_KS_RTL_OP_V1 ([0-7]{3}) ([0-9]+) ([0-9]+)",line)
        if not row or row[1] in counts or not 0<int(row[2])<=int(row[3]):
            raise ValueError("invalid KS10 RTL opcode totals")
        op,n,t = row.groups()
        if int(op,8)<0o100 or int(op,8)==0o256 or int(op,8)>=0o700:
            raise ValueError("unsupported KS10 RTL opcode")
        counts[op] = {"intervals":int(n),"ticks":int(t),"nominal_ns":150*int(t)}
    if (total+1!=int(stops[0]) or total!=sum(r["intervals"] for r in counts.values()) or
            ticks!=sum(r["ticks"] for r in counts.values()) or traps>ticks or hits>ticks):
        raise ValueError("inconsistent KS10 RTL profile totals")
    return {"schema":"p10perf-ks10-rtl-v1","model":model,
            "configuration":"KS10-RTL-v10-exec-identity-cold-cache-150ns",
            "intervals":total,"priced_intervals":total,"unpriced_intervals":0,
            "complete":True,"ticks":ticks,"nominal_ns":150*ticks,
            "cache_accepts":hits,"arithmetic_traps":traps,"opcodes":counts,
            "first_fetch_excluded":True,"terminal_instruction_excluded":True}


# Only the explicit case classes supported by the KS10 observer.
# The historical table is the sole source of cost values.
KS10_CASES = frozenset((5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                       17, 18, 19, 21, 24, 25, 26, 38, 39, 40, 64, 65,
                       95, 96, 99, 102, 117, 118, 119, 120))


def read_ks10_report(text):
    """Report DSKFA class matches, not a calibrated elapsed time."""
    metadata, sep, body = text.partition("========== klh10 output ==========\n")
    output, diag_sep, diagnostics = body.partition(
        "========== backend diagnostics ==========\n")
    required = ("machine=ks10", "emulator=klh10", "termination=HALT",
                "rc=0", "result=PASS")
    if not sep or not diag_sep or any(
            metadata.splitlines().count(k) != 1 for k in required):
        raise ValueError("not a successful KS10 KLH10 p10run report")
    stops = STOP.findall(output)
    if len(stops) != 1:
        raise ValueError("missing or duplicate HALT record")
    lines = [line for line in diagnostics.splitlines()
             if line.startswith("P10PERF_")]
    if len(lines) < 2 or lines[-1] != "P10PERF_KS_END_V1":
        raise ValueError("missing or unavailable KS10 class profile")
    header = re.fullmatch(r"P10PERF_KS_V1 ([0-9a-f]{64}) ([0-9]+)", lines[0])
    if not header:
        raise ValueError("invalid KS10 profile header")
    model, total = header.groups()
    total = int(total)
    raw = reference_text("ks10")
    table = {int(r["case"]): r for r in csv.DictReader(
        io.StringIO("\n".join(line for line in raw.splitlines()
                               if not line.startswith("#"))), delimiter="\t")}
    cases, unknown = {}, {}
    subtotal = 0
    for line in lines[1:-1]:
        case = re.fullmatch(r"P10PERF_KS_CASE_V1 ([0-9]+) ([0-9]+)", line)
        op = re.fullmatch(r"P10PERF_KS_UNKNOWN_V1 ([0-7]{3}) ([0-9]+)", line)
        if case:
            key, count = map(int, case.groups())
            if (key in cases or key not in KS10_CASES or key not in table or
                    table[key]["status"] != "ok" or count <= 0):
                raise ValueError("invalid KS10 reference case")
            row = table[key]
            ns = Decimal(row["dec_us"]) * 1000
            if ns <= 0 or ns != int(ns):
                raise ValueError("invalid KS10 reference time")
            cost = int(ns) * count
            cases[key] = {"operation": row["operation"], "intervals": count,
                          "reference_ns": int(ns), "proxy_ns": cost}
            subtotal += cost
        elif op:
            key, count = op.groups()
            count = int(count)
            if key in unknown or count <= 0:
                raise ValueError("invalid KS10 unknown opcode")
            unknown[key] = count
        else:
            raise ValueError("invalid KS10 profile record")
    matched = sum(r["intervals"] for r in cases.values())
    if matched + sum(unknown.values()) != total or total + 1 != int(stops[0]):
        raise ValueError("inconsistent KS10 profile totals")
    return {"schema": "p10perf-ks10-v1", "model": model,
            "reference_sha256": hashlib.sha256(raw.encode("ascii")).hexdigest(),
            "intervals": total, "matched_intervals": matched,
            "unmatched_intervals": total - matched,
            "reference_proxy_subtotal_ns": subtotal,
            "calibrated": False, "cases": cases, "unknown_opcodes": unknown,
            "terminal_instruction_excluded": True}


def report_ks10(profile):
    print("KS10 DSKFA diagnostic class reference (not calibrated elapsed time)")
    print("Matched instructions: %d / %d (HALT excluded)" %
          (profile["matched_intervals"], profile["intervals"]))
    print("Reference-cost proxy subtotal: %d ns" %
          profile["reference_proxy_subtotal_ns"])
    for case, row in sorted(profile["cases"].items()):
        print("%3d %12d %12d  %s" %
              (case, row["intervals"], row["proxy_ns"], row["operation"]))
    if profile["unknown_opcodes"]:
        print("Unmatched opcodes:")
        for op, count in sorted(profile["unknown_opcodes"].items()):
            print("%s %12d" % (op, count))
    print("Diagnostic fixture/cache equivalence not established; no speed comparison.")


KL10_CASES = frozenset((5, 6, 7, 8, 10, 11, 13, 22, 31, 32, 33,
                       34, 35, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48))


def read_kl10_report(text):
    """Report DFKFB class matches, not a calibrated elapsed time."""
    metadata, sep, body = text.partition("========== klh10-kl output ==========\n")
    output, diag_sep, diagnostics = body.partition(
        "========== backend diagnostics ==========\n")
    required = ("machine=kl10", "emulator=klh10-kl", "termination=HALT",
                "rc=0", "result=PASS")
    if not sep or not diag_sep or any(
            metadata.splitlines().count(k) != 1 for k in required):
        raise ValueError("not a successful KL10 KLH10 p10run report")
    stops = STOP.findall(output)
    if len(stops) != 1:
        raise ValueError("missing or duplicate HALT record")
    lines = [line for line in diagnostics.splitlines()
             if line.startswith("P10PERF_")]
    if len(lines) < 2 or lines[-1] != "P10PERF_KL_END_V1":
        raise ValueError("missing or unavailable KL10 class profile")
    header = re.fullmatch(r"P10PERF_KL_V1 ([0-9a-f]{64}) ([0-9]+)", lines[0])
    if not header:
        raise ValueError("invalid KL10 profile header")
    model, total = header.groups()
    total = int(total)
    raw = reference_text("kl10", "dfkfb")
    table = {int(r["case"]): r for r in csv.DictReader(
        io.StringIO("\n".join(line for line in raw.splitlines()
                               if not line.startswith("#"))), delimiter="\t")}
    cases, unknown = {}, {}
    subtotal = 0
    for line in lines[1:-1]:
        case = re.fullmatch(r"P10PERF_KL_CASE_V1 ([0-9]+) ([0-9]+)", line)
        op = re.fullmatch(r"P10PERF_KL_UNKNOWN_V1 ([0-7]{3}) ([0-9]+)", line)
        if case:
            key, count = map(int, case.groups())
            if (key in cases or key not in KL10_CASES or key not in table or
                    count <= 0):
                raise ValueError("invalid KL10 reference case")
            row = table[key]
            ns = Decimal(row["time_ns"])
            if ns <= 0 or ns != int(ns):
                raise ValueError("invalid KL10 reference time")
            cost = int(ns) * count
            cases[key] = {"operation": row["operation"], "intervals": count,
                          "reference_ns": int(ns), "proxy_ns": cost}
            subtotal += cost
        elif op:
            key, count = op.groups()
            count = int(count)
            if key in unknown or count <= 0:
                raise ValueError("invalid KL10 unknown opcode")
            unknown[key] = count
        else:
            raise ValueError("invalid KL10 profile record")
    matched = sum(r["intervals"] for r in cases.values())
    if matched + sum(unknown.values()) != total or total + 1 != int(stops[0]):
        raise ValueError("inconsistent KL10 profile totals")
    return {"schema": "p10perf-kl10-v1", "model": model,
            "reference_sha256": hashlib.sha256(raw.encode("ascii")).hexdigest(),
            "intervals": total, "matched_intervals": matched,
            "unmatched_intervals": total - matched,
            "reference_proxy_subtotal_ns": subtotal,
            "calibrated": False, "cases": cases, "unknown_opcodes": unknown,
            "terminal_instruction_excluded": True}


def report_kl10(profile):
    print("KL10 DFKFB diagnostic class reference (not calibrated elapsed time)")
    print("Matched instructions: %d / %d (HALT excluded)" %
          (profile["matched_intervals"], profile["intervals"]))
    print("Reference-cost proxy subtotal: %d ns" %
          profile["reference_proxy_subtotal_ns"])
    for case, row in sorted(profile["cases"].items()):
        print("%3d %12d %12d  %s" %
              (case, row["intervals"], row["proxy_ns"], row["operation"]))
    if profile["unknown_opcodes"]:
        print("Unmatched opcodes:")
        for op, count in sorted(profile["unknown_opcodes"].items()):
            print("%s %12d" % (op, count))
    print("Diagnostic fixture/cache equivalence not established; no speed comparison.")


def report_ki10(profile):
    print("KI10 nominal model: " + profile["configuration"])
    print("Priced instructions: %d / %d (HALT excluded)" %
          (profile["priced_intervals"], profile["intervals"]))
    print("Execution %s: %d..%d ns (instruction fetch excluded)" %
          ("total" if profile["complete"] else "priced subtotal ONLY",
           profile["execution_ns_min"], profile["execution_ns_max"]))
    if profile["complete"]:
        print("Residual instruction fetch allowance: %d..%d ns" %
              (profile["fetch_ns_min"], profile["fetch_ns_max"]))
        print("Nominal model interval: %d..%d ns (not measured physical time)" %
              (profile["nominal_ns_min"], profile["nominal_ns_max"]))
    print("Opcode   Instructions      Priced  Execution ns min..max")
    for op, row in sorted(profile["opcodes"].items()):
        print("%s %14d %11d %11d..%d" %
              (op, row["intervals"], row["priced_intervals"],
               row["execution_ns_min"], row["execution_ns_max"]))


def report_ka10(profile):
    print("KA10 nominal model: " + profile["configuration"])
    print("Priced instructions: %d / %d (HALT excluded)" %
          (profile["priced_intervals"], profile["intervals"]))
    print("Nominal %s: %d ns (not measured physical time)" %
          ("total" if profile["complete"] else "priced subtotal ONLY",
           profile["nominal_ns"]))
    if "backend_extra_steps" in profile:
        print("Extra backend steps: %d indirect, %d byte phase, %d BLT repeat" %
              (profile["indirect_decode_steps"], profile["byte_phase_steps"],
               profile["blt_repeat_steps"]))
    print("Opcode   Instructions      Priced  Nominal ns")
    for op, row in sorted(profile["opcodes"].items()):
        print("%s %14d %11d %11d" %
              (op, row["intervals"], row["priced_intervals"], row["nominal_ns"]))



def report(profile):
    if profile["schema"] == "p10perf-ks10-rtl-v1":
        print("KS10 RTL nominal timing (not physical calibration)")
        print("Completed outer intervals: %d" % profile["intervals"])
        print("T clocks: %d; nominal ns: %d" % (profile["ticks"],profile["nominal_ns"]))
        print("Opcode   Intervals       T clocks")
        for op,row in sorted(profile["opcodes"].items(),key=lambda x:(-x[1]["ticks"],x[0])):
            print("%s %13d %14d" % (op,row["intervals"],row["ticks"]))
        return
    if profile["schema"] == "p10perf-kl10-v1":
        return report_kl10(profile)
    if profile["schema"] == "p10perf-ks10-v1":
        return report_ks10(profile)
    if profile["schema"] == "p10perf-ki10-v1":
        return report_ki10(profile)
    if profile["schema"].startswith("p10perf-ka10-v"):
        return report_ka10(profile)
    if profile["schema"].startswith("p10perf-ka10-rtl-it0-"):
        print("KA10 experimental RTL IT0 intervals (not physical calibration)")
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
    if any(p["schema"] == "p10perf-ks10-rtl-v1" for p in (old,new)):
        if old["schema"]!=new["schema"] or old["model"]!=new["model"]:
            raise ValueError("different KS10 RTL model identifiers")
        if not old["complete"] or not new["complete"] or old["ticks"]<=0:
            raise ValueError("KS10 RTL comparison requires complete nonempty baseline")
        delta=Decimal(new["ticks"]-old["ticks"])*100/old["ticks"]
        print("KS10 RTL nominal ns: %d -> %d (%+.4f%%)" %
              (old["nominal_ns"],new["nominal_ns"],delta))
        return int(delta>threshold)
    if any(p["schema"] == "p10perf-kl10-v1" for p in (old, new)):
        raise ValueError("KL10 reference proxy is not a calibrated comparison model")
    if any(p["schema"] == "p10perf-ks10-v1" for p in (old, new)):
        raise ValueError("KS10 reference proxy is not a calibrated comparison model")
    if (old["schema"] == "p10perf-ki10-v1" or
            new["schema"] == "p10perf-ki10-v1"):
        if old["schema"] != new["schema"] or old["model"] != new["model"]:
            raise ValueError("different model identifiers")
        if not old["complete"] or not new["complete"]:
            raise ValueError("KI10 comparison requires complete timing coverage")
        if old["nominal_ns_min"] <= 0:
            raise ValueError("baseline contains no priced instructions")
        # Independent conservative intervals: no claim of equivalence
        # merely because modeled bounds coincide.
        lo = Decimal(new["nominal_ns_min"] - old["nominal_ns_max"]) * 100 / old["nominal_ns_max"]
        hi = Decimal(new["nominal_ns_max"] - old["nominal_ns_min"]) * 100 / old["nominal_ns_min"]
        print("KI10 nominal change interval: %+.4f%% .. %+.4f%%" % (lo, hi))
        if hi <= threshold:
            return 0
        if lo > threshold:
            return 1
        raise ValueError("KI10 comparison inconclusive at requested threshold")
    if (old["schema"].startswith("p10perf-ka10-v") or
            new["schema"].startswith("p10perf-ka10-v")):
        if old["schema"] != new["schema"] or old["model"] != new["model"]:
            raise ValueError("different model identifiers")
        if not old["complete"] or not new["complete"]:
            raise ValueError("KA10 comparison requires complete timing coverage")
        if old["nominal_ns"] <= 0:
            raise ValueError("baseline contains no priced instructions")
        delta = Decimal(new["nominal_ns"] - old["nominal_ns"]) * 100 / old["nominal_ns"]
        print("KA10 nominal ns: %d -> %d (%+.4f%%)" %
              (old["nominal_ns"], new["nominal_ns"], delta))
        return int(delta > threshold)
    if (old["schema"].startswith("p10perf-ka10-rtl-it0-") or
            new["schema"].startswith("p10perf-ka10-rtl-it0-")):
        if old["schema"] != new["schema"]:
            raise ValueError("different RTL IT0 model schemas")
        print("KA10 experimental RTL IT0 comparison, not physical timing")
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
    ref = sub.add_parser("reference", help="historical or qualified sample reference TSV, not a runtime model")
    ref.add_argument("--machine", choices=REFERENCE_MACHINES, default="pdp6")
    ref.add_argument("--dataset", choices=("default", "instructions", "traps", "faults", "pi", "pi-sequences", "pi-user", "pi-devices", "pi-transfers", "pi-block", "io", "io-traps", "io-user", "io-attached-traps", "pi-contention", "dfkfb", "zotz"),
                     default="default",
                     help="PDP-6: checked instruction/trap/fault samples; KL10: supplementary DEC timing")
    sub.add_parser("memory-reference",
                   help="DEC F-67 Type 162/161C memory access times (ns)")
    args = parser.parse_args()
    try:
        if args.command == "reference":
            sys.stdout.write(reference_text(args.machine, args.dataset))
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
