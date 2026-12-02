#!/usr/bin/env python3
"""Compare executed V130R1 control words with the verified V117 store.

Compare payloads without the next-address field, retaining all other
bits. A match is evidence of an identical encoded operation, not
proof that the two ROMs execute equivalent control flow.
"""
import argparse
from collections import Counter, defaultdict
import importlib.util
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "sequence", HERE / "p10perf-ks10-seq-v2.py")
seq = importlib.util.module_from_spec(spec)
spec.loader.exec_module(seq)

PAYLOAD = (1 << 96) - 1
AOJA = "344400035104"


def summarize(old, current, drom, stream):
    matches = defaultdict(list)
    for address, word in sorted(old.items()):
        matches[word & PAYLOAD].append(address)
    boundaries = []
    observed = Counter()
    ticks = Counter()
    short = Counter()
    prev_enable = None
    pending_boundary = None

    def records():
        nonlocal prev_enable, pending_boundary
        for line in stream:
            if line.startswith("KSIR "):
                fields = line.split()
                if len(fields) == 5 and fields[1] == AOJA:
                    seq.require(pending_boundary is None and len(boundaries) < 2,
                                "unexpected AOJA boundary")
                    pending_boundary = int(fields[2])
                    boundaries.append(pending_boundary)
            if line.startswith("KSRTL "):
                fields = [int(x, 16) for x in line.split()[1:]]
                seq.require(len(fields) == len(seq.FPGA_FIELDS),
                            "invalid FPGA observation")
                clock, address, _, word = fields[:4]
                if pending_boundary is not None:
                    seq.require(clock == pending_boundary and fields[22] and
                                fields[24] and fields[25] and fields[26] == 0o344,
                                "AOJA marker does not match an IR-load clock")
                    pending_boundary = None
                in_interval = (bool(boundaries) and clock > boundaries[0] and
                               (len(boundaries) == 1 or clock <= boundaries[1]))
                if in_interval:
                    seq.require(fields[29] == 1, "not a native T-clock interval")
                if fields[22]:
                    if in_interval:
                        seq.require(prev_enable is not None, "missing previous CR enable")
                        observed[address] += 1
                        elapsed = clock - prev_enable
                        ticks[address] += elapsed
                        # Exclude fast shifts and page-fail transitions.
                        if (not seq.field(word, 79, 79) and not fields[21]
                                and elapsed < 2 + seq.field(word, 69, 71)):
                            short[address] += 1
                    prev_enable = clock
            yield line

    # Full trace verification is mandatory, including ROM identity and
    # dynamic successor, continuity, DROM latch and end marker checks.
    seq.replay_fpga(current, drom, records())
    seq.require(pending_boundary is None and len(boundaries) == 2 and
                boundaries[1] > boundaries[0],
                "expected exactly two DSKFA AOJA boundaries")
    # Include the last AOJA edge, not the first. Charge each elapsed
    # interval to the microword whose CR enable terminates it.
    seq.require(sum(ticks.values()) == boundaries[1] - boundaries[0],
                "incomplete control-clock accounting")
    rows = []
    for address, count in sorted(observed.items()):
        word = current[address]
        candidates = matches.get(word & PAYLOAD, [])
        rows.append({
            "address": "%04o" % address,
            "count": count,
            "encoded_ticks": count * (2 + seq.field(word, 69, 71)),
            "observed_ticks": ticks[address],
            "short_nonshift_intervals": short[address],
            "same_address_payload": address in candidates,
            "v117_payload_addresses": ["%04o" % a for a in candidates],
        })
    return {
        "schema": "p10perf-ks10-trace-compare-v1",
        "calibrated": False,
        "boundary_clocks": boundaries,
        "interval_ticks": boundaries[1] - boundaries[0],
        "count": sum(observed.values()),
        "matched_payload_count": sum(r["count"] for r in rows
                                     if r["v117_payload_addresses"]),
        "short_nonshift_intervals": sum(short.values()),
        "rows": rows,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("v117", type=Path)
    parser.add_argument("crom", type=Path)
    parser.add_argument("drom", type=Path)
    parser.add_argument("trace", type=Path)
    args = parser.parse_args()
    try:
        old, _, _ = seq.load_control(args.v117)
        current = seq.fpga_rom(args.crom, 4096, 27, seq.FPGA_CROM_SHA)
        drom = seq.fpga_rom(args.drom, 512, 9, seq.FPGA_DROM_SHA)
        with args.trace.open(encoding="ascii") as stream:
            result = summarize(old, current, drom, stream)
        print(json.dumps(result, indent=2, sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.exit(2, "p10perf-ks10-trace-compare-v1: %s\n" % exc)


if __name__ == "__main__":
    main()
