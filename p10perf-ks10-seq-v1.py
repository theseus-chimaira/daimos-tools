#!/usr/bin/env python3
"""Replay observed KS10 V117 microsequencer inputs, not CPU instructions.

The DEC listing gives the mux and skip encodings. Input values must come
from an actual trace or an explicit test fixture. No branch prediction,
memory timing or missing datapath state is inferred.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

# Encodings actually present in the recovered V117 control store.
# See DEC listing source lines 766--860: active-low enable groups.
DISPATCH = frozenset((0o01, 0o12, 0o13, 0o31, 0o34, 0o35,
                      0o37, 0o41, 0o62, 0o64, 0o65, 0o66, 0o67, 0o70))
SKIP = frozenset((0o04, 0o12, 0o31, 0o32, 0o33, 0o34, 0o35,
                  0o36, 0o37, 0o42, 0o51, 0o52, 0o53,
                  0o55, 0o56, 0o57, 0o61, 0o62, 0o63, 0o64,
                  0o65, 0o66, 0o67, 0o70))
# Hash of sorted address + raw octal word, not the surrounding listing.
CONTROL_SHA = "d041f149fcc47e0ebaef445f280aa3f668d1027455911989bf1bee0ee6afdb98"
DROM_SHA = "42cff6c3bf43f6464bde1336d1fd2eedd5622840ee07e312bfa3875f0a28ddac"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def field(word, first, last, width=108):
    return (word >> (width - 1 - last)) & ((1 << (last - first + 1)) - 1)


def bounded(value, bits, name):
    require(type(value) is int and 0 <= value < (1 << bits),
            "missing or invalid " + name)
    return value


def input_value(state, name, bits):
    return bounded(state.get(name), bits, name)


def drom_targets(word, ac):
    """The J/ACDISP and immediate AREAD muxes (V117 lines 1204--1243)."""
    bounded(word, 36, "dispatch word")
    bounded(ac, 4, "ac")
    j = field(word, 12, 23, 36)
    if field(word, 24, 24, 36):
        j = (j & ~15) | ac
    aread = j if field(word, 25, 25, 36) else 0o40 | field(word, 2, 5, 36)
    return j, aread


def resolve(word, state):
    """Resolve the next address from externally observed mux inputs.

    skip10/20/40: integer masks, bit zero is selector 1.
    diag/ret/j/aread: 12-bit dispatch addresses.
    Other dispatch inputs are already decoded 4-bit values.
    """
    bounded(word, 108, "control word")
    disp, skip = field(word, 57, 62), field(word, 63, 68)
    require(disp in DISPATCH and skip in SKIP, "unrecognized V117 sequencer encoding")
    for key in ("reset", "page_fail"):
        require(type(state.get(key, False)) is bool, "invalid " + key)
    if state.get("reset", False):
        return 0
    if state.get("page_fail", False):
        return 0o3777
    selector = disp & 7
    addr = field(word, 0, 11)
    if disp == 0o01:
        # The manual's mux table does not specify the simultaneous
        # low-half selections. This is a return/DP dispatch in V117.
        # The FPGA chooses the DP18 low nibble; conservatively accept
        # only when OR-ing the low return bits would give the same
        # final address. V117 uses this at 3051 (divide sign return).
        ret = input_value(state, "ret", 12)
        addr |= (ret & ~15) | input_value(state, "dp18", 4)
        require((addr | (ret & 15)) == addr,
                "ambiguous simultaneous return/datapath dispatch")
    else:
        if not (disp & 0o20):
            name = ("diag", "ret", "j", "aread")[selector & 3]
            addr |= input_value(state, name, 12) & ~15
        if not (disp & 0o10):
            name = ("diag", "ret", "mul", "pf", "ni", "byte", "ea", "scad")[selector]
            addr |= input_value(state, name, 12 if selector < 2 else 4) & 15
        if not (disp & 0o40):
            name = ("zero", "dp18", "j", "aread", "norm", "dp32",
                    "drom_a", "drom_b")[selector]
            if name != "zero":
                addr |= input_value(state, name, 12 if name in ("j", "aread") else 4) & 15

    sel = skip & 7
    if sel:
        for mask, name in ((0o10, "skip10"), (0o20, "skip20"), (0o40, "skip40")):
            if not (skip & mask):
                if input_value(state, name, 7) & (1 << (sel - 1)):
                    addr |= 1
    require(addr < 2048, "successor outside V117 control store")
    return addr


def load_control(path):
    raw = Path(path).read_bytes()
    source = json.loads(raw)
    require(source.get("schema") == "p10perf-microcode-v1" and
            source.get("machine") == "ks10", "expected KS10 extraction")

    def read(section, count, address_re, digits, expected_sha):
        table = {}
        digest = hashlib.sha256()
        for key, row in sorted(source[section].items()):
            require(re.fullmatch(address_re, key) is not None and
                    re.fullmatch(r"[0-7]{%d}" % digits, row["word"]) is not None,
                    "invalid " + section + " entry")
            digest.update(("%s %s\n" % (key, row["word"])).encode("ascii"))
            table[int(key, 8)] = int(row["word"], 8)
        require(len(table) == count and digest.hexdigest() == expected_sha,
                "not the recovered V117 " + section + " store")
        return table

    control = read("control", 2010, r"[0-3][0-7]{3}", 36, CONTROL_SHA)
    drom = read("dispatch", 512, r"[0-7]{3}", 12, DROM_SHA)
    return control, drom, hashlib.sha256(raw).hexdigest()


def decode_drom(state, drom):
    """Derive dispatch mux inputs from the observed instruction fields."""
    if "opcode" not in state:
        require(not any(k in state for k in ("j", "aread", "drom_a", "drom_b", "ac")),
                "dispatch inputs require observed opcode and ac")
        return
    op = input_value(state, "opcode", 9)
    ac = input_value(state, "ac", 4)
    word = drom[op]
    j, aread = drom_targets(word, ac)
    for name, value in (("j", j), ("aread", aread),
                        ("drom_a", field(word, 2, 5, 36)),
                        ("drom_b", field(word, 8, 11, 36))):
        require(name not in state or state[name] == value,
                "inconsistent decoded dispatch input " + name)
        state[name] = value


def replay(control, drom, records):
    """Stream trace records; require continuity and explicit next addresses."""
    previous = None
    count = ticks = fast = memory = calls = 0
    for line in records:
        if not line.strip():
            continue
        row = json.loads(line)
        require(isinstance(row, dict), "trace record must be an object")
        address = input_value(row, "address", 11)
        expected = input_value(row, "next", 11)
        require(previous is None or previous == address, "discontinuous trace")
        require(address in control and expected in control,
                "unpopulated control address")
        word = control[address]
        decode_drom(row, drom)
        require(resolve(word, row) == expected, "microsequence mismatch at %04o" % address)
        count += 1
        ticks += 2 + field(word, 69, 71)
        fast += field(word, 79, 79)
        memory += field(word, 76, 76)
        calls += field(word, 80, 80)
        previous = expected
    require(count > 0, "empty microinstruction trace")
    return {"microinstructions": count, "encoded_minimum_tick_sum": ticks,
            "fast_shift_words": fast, "memory_control_words": memory,
            "call_words": calls, "next_address": "%04o" % previous,
            "calibrated": False,
            "note": "The sum of encoded TIME fields is not elapsed time. "
                    "Fast shifts, memory waits, and return-stack inputs are not simulated."}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("control", help="V117 JSON from p10perf-source-v1")
    parser.add_argument("trace", help="NDJSON observations, or - for stdin")
    args = parser.parse_args()
    try:
        control, drom, digest = load_control(args.control)
        if args.trace == "-":
            result = replay(control, drom, sys.stdin)
        else:
            with open(args.trace, encoding="ascii") as stream:
                result = replay(control, drom, stream)
        result["schema"] = "p10perf-ks10-seq-v1"
        result["control_sha256"] = digest
        print(json.dumps(result, indent=2, sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        parser.exit(2, "p10perf-ks10-seq-v1: %s\n" % exc)


if __name__ == "__main__":
    main()
