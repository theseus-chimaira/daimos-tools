#!/usr/bin/env python3
"""Reproduce the DSKFAA0 SETRUN, ITRCLK and CALC integer rules.

Input is the local extraction from p10perf-source-word-layout. No historical
timing is invented; calculation accepts externally measured raw times.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re

MASK = (1 << 18) - 1
AOJA_CC = (0o344 << 27) | (0o10 << 23)
LAYOUTS = {"cache_allowed": 512, "cache_inhibited": 2000}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def octal(value, digits):
    require(isinstance(value, str) and
            re.fullmatch(r"[0-7]{%d}" % digits, value) is not None,
            "invalid octal field")
    return int(value, 8)


def integer(value, minimum, maximum):
    require(type(value) is int and minimum <= value <= maximum,
            "invalid integer field")
    return value


def load(path):
    raw = Path(path).read_bytes()
    source = json.loads(raw)
    require(source["schema"] == "p10perf-dskfaa0-v2",
            "expected corrected DSKFAA0 v2 extraction (regenerate with p10perf-source-word-layout)")
    code = octal(source["code_address"], 6)
    cache = octal(source["cache_area_address"], 6)
    require(cache < code < cache + 512 and cache + 2002 <= MASK,
            "invalid code layout")
    entries = {}
    printed = 0
    for row in source["entries"]:
        address = row["measurement_address"]
        require(octal(address, 6) == octal(row["entry_address"], 6) + 3
                and address not in entries, "invalid measurement address")
        if row["case"] is not None:
            printed += 1
            require(row["case"] == printed, "invalid case order")
        words = [octal(w, 12) for w in row["words"]]
        require(1 <= len(words) <= 3 and all(words), "invalid timed group")
        integer(row["divisor"], 1, 0o777)
        require(type(row["user_flag"]) is bool, "invalid user flag")
        require(len(row["corrections"]) <= 3, "too many corrections")
        for correction in row["corrections"]:
            target = correction["measurement_address"]
            require(target in entries or target == address,
                    "invalid correction target")
            require(type(correction["sign"]) is int and
                    correction["sign"] in (-1, 1), "invalid correction sign")
        for layout, limit in LAYOUTS.items():
            n = (cache + limit - code + len(words) - 1) // len(words)
            require(row["groups_per_loop"][layout] == n, "invalid group count")
        entries[address] = row
    require(len(entries) == 125 and printed == 123, "invalid table size")
    return source, entries, hashlib.sha256(raw).hexdigest()


def loop(source, row, layout):
    """SETRUN copies whole groups until T >= CODSIZ, then appends AOJA."""
    start = octal(source["code_address"], 6)
    end = octal(source["cache_area_address"], 6) + LAYOUTS[layout]
    group = [octal(w, 12) for w in row["words"]]
    words = []
    address = start
    while address < end:
        for word in group:
            if word & MASK == 1:
                word = (word & ~MASK) | (address + 1)
            words.append(word)
            address += 1
    require(len(words) // len(group) == row["groups_per_loop"][layout],
            "SETRUN group count mismatch")
    words.append(AOJA_CC | start)
    return {"measurement_address": row["measurement_address"],
            "case": row["case"], "layout": layout,
            "code_address": "%06o" % start, "aoja_address": "%06o" % address,
            "words_per_group": len(group),
            "groups_per_loop": row["groups_per_loop"][layout],
            "words": ["%012o" % w for w in words]}


def itrclk(row, layout, code, loops, pc):
    """ITRCLK lines 871--878: interrupted PC and completed loop count."""
    groups = row["groups_per_loop"][layout]
    width = len(row["words"])
    integer(loops, 0, (1 << 35) - 1)
    integer(pc, code, code + groups * width)
    iterations = loops * groups + (pc - code) // width
    require(0 < iterations < (1 << 35), "invalid iteration count")
    result = 1000000000 // iterations
    require(result <= MASK, "raw timing exceeds diagnostic halfword")
    return result


def calculate(entries, raw):
    """CALC reads raw HLRZ values, including self references, not net times."""
    for address, value in raw.items():
        require(address in entries, "unknown raw timing address")
        integer(value, 0, MASK)
    rows = []
    for address, row in entries.items():
        if row["case"] is None:
            continue
        needed = {address} | {c["measurement_address"] for c in row["corrections"]}
        missing = sorted(needed - raw.keys())
        result = None
        if not missing:
            net = raw[address] + sum(c["sign"] * raw[c["measurement_address"]]
                                     for c in row["corrections"])
            # IDIV truncates toward zero; the following SKIPGE/MOVEI
            # clamps negative results. For nonnegative results use floor.
            result = max(0, net) // row["divisor"]
        rows.append({"case": row["case"], "measurement_address": address,
                     "raw_ns": raw.get(address), "corrected_ns": result,
                     "missing": missing})
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("extraction")
    sub = parser.add_subparsers(dest="command", required=True)
    l = sub.add_parser("loop")
    l.add_argument("address", help="six-digit octal measurement address")
    l.add_argument("--layout", choices=LAYOUTS, required=True)
    c = sub.add_parser("calculate")
    c.add_argument("measurements", help="JSON raw_ns mapping or timer observations")
    args = parser.parse_args()
    try:
        source, entries, digest = load(args.extraction)
        if args.command == "loop":
            result = loop(source, entries[args.address], args.layout)
            result["schema"] = "p10perf-dskfa-loop-v1"
        else:
            data = json.loads(Path(args.measurements).read_text(encoding="ascii"))
            require(data["extraction_sha256"] == digest, "extraction mismatch")
            require(data["layout"] in LAYOUTS, "invalid measurement layout")
            require(("raw_ns" in data) != ("timer_observations" in data),
                    "supply exactly one measurement format")
            if "raw_ns" in data:
                raw = data["raw_ns"]
                require(isinstance(raw, dict), "invalid raw timing map")
                method = "external_raw_ns"
            else:
                raw = {}
                for address, obs in data["timer_observations"].items():
                    raw[address] = itrclk(entries[address], data["layout"],
                                          octal(source["code_address"], 6),
                                          obs["loops"], octal(obs["pc"], 6))
                method = "one_second_reciprocal"
            result = {"schema": "p10perf-dskfa-calc-v1",
                      "layout": data["layout"], "method": method,
                      "raw_ns": raw, "cases": calculate(entries, raw),
                      "calibrated": False}
        result["extraction_sha256"] = digest
        print(json.dumps(result, indent=2, sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        parser.exit(2, "p10perf-dskfa-word-layout: %s\n" % exc)


if __name__ == "__main__":
    main()
