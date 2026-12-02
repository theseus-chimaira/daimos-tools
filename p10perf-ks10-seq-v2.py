#!/usr/bin/env python3
"""Replay observed KS10 V117 or FPGA V130R1 microsequencer inputs.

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


def resolve(word, state, fpga=False):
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
        return 0o7777 if fpga else 0o3777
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
        require(fpga or (addr | (ret & 15)) == addr,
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
    require(addr < (4096 if fpga else 2048), "successor outside control store")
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


# Exact generated V130R1 4K images (upstream AWK, SERIALNUM=2020).
# Hashes include unused zero words and FPGA-specific ROM modifications.
FPGA_CROM_SHA = "2784665421c98a0fe1582c4b1836e9d0b8f185c3d584ad4c3ab77707d0340d33"
FPGA_DROM_SHA = "5780928f29443df2ad808b61675d6feac48f5ce46a6a1bc995e643abd9fb66e8"


def fpga_rom(path, count, digits, expected):
    words = []
    digest = hashlib.sha256()
    for line in Path(path).read_text(encoding="ascii").splitlines():
        token = line.partition("//")[0].strip()
        if not token:
            continue
        require(re.fullmatch(r"[0-9a-fA-F]{%d}" % digits, token) is not None,
                "invalid ROM word")
        word = int(token, 16)
        words.append(word)
        digest.update(("%027x\n" % word).encode("ascii"))
    require(len(words) == count and digest.hexdigest() == expected,
            "unexpected FPGA ROM image")
    return words


# One record per phase-1 clock, including clocks with CR disabled.
# Hex fields are sampled before the rising-edge state updates.
FPGA_FIELDS = ("clock", "address", "next", "crom", "drom", "opcode", "ac",
               "diag", "ret", "mul", "pf", "ni", "byte", "ea", "scad",
               "norm", "dp18", "dp32", "skip40", "skip20", "skip10",
               "page_fail", "cr", "dp", "ex", "load_ir", "dbus_op",
               "bus_wait", "speed_wait", "t_tick")


def replay_fpga(control, drom, records):
    previous = None
    latched = None
    cycles = count = ticks = fast = memory = calls = 0
    bus_wait = speed_wait = t_ticks = dp_enables = 0
    ended = False
    for line in records:
        if line.startswith("KSRTL_END "):
            require(not ended and line.split() == ["KSRTL_END", str(cycles)],
                    "FPGA trace end count mismatch")
            ended = True
            continue
        if not line.startswith("KSRTL "):
            continue
        values = line.split()[1:]
        require(len(values) == len(FPGA_FIELDS) and
                all(re.fullmatch(r"[0-9a-fA-F]+", x) for x in values),
                "malformed FPGA observation")
        state = dict(zip(FPGA_FIELDS, (int(x, 16) for x in values)))
        require(not ended and state["clock"] == cycles + 1,
                "FPGA trace clock sequence mismatch")
        address = input_value(state, "address", 12)
        expected = input_value(state, "next", 12)
        require(previous is None or previous == address,
                "FPGA trace discontinuity")
        word = control[address]
        require(word != 0 and state["crom"] == word,
                "FPGA control word mismatch at %04o" % address)
        actual_drom = input_value(state, "drom", 36)
        if latched is None:
            # Verilator starts the synchronous DROM register at zero.
            require(actual_drom == 0, "trace must begin after reset")
            latched = 0
        require(actual_drom == latched, "FPGA DROM latch mismatch")
        if latched != 0:
            require(latched == drom[input_value(state, "opcode", 9)],
                    "FPGA DROM/IR mismatch")
        j, aread = drom_targets(latched, input_value(state, "ac", 4))
        state.update(j=j, aread=aread, drom_a=field(latched, 2, 5, 36),
                     drom_b=field(latched, 8, 11, 36))
        # SV [1:7] is MSB-first; resolve() uses selector 1 at bit 0.
        for key in ("skip40", "skip20", "skip10"):
            state[key] = int(format(input_value(state, key, 7), "07b")[::-1], 2)
        for key in ("page_fail", "cr", "dp", "ex", "load_ir",
                    "bus_wait", "speed_wait", "t_tick"):
            state[key] = bool(input_value(state, key, 1))
        require(state["load_ir"] == bool(field(word, 51, 51) and
                                          field(word, 54, 56) == 1),
                "FPGA load-IR decode mismatch")
        if state["ex"] and state["load_ir"]:
            latched = drom[input_value(state, "dbus_op", 9)]
        cycles += 1
        bus_wait += state["bus_wait"]
        speed_wait += state["speed_wait"]
        t_ticks += state["t_tick"]
        dp_enables += state["dp"]
        if state["cr"]:
            require(resolve(word, state, fpga=True) == expected,
                    "FPGA microsequence mismatch at %04o" % address)
            count += 1
            ticks += 2 + field(word, 69, 71)
            fast += field(word, 79, 79)
            memory += field(word, 76, 76)
            calls += field(word, 80, 80)
            previous = expected
        else:
            previous = address
    require(count > 0 and ended, "empty or unterminated FPGA trace")
    return {"schema": "p10perf-ks10-fpga-trace-v1",
            "model": "V130R1-4K-serial2020",
            "control_sha256": FPGA_CROM_SHA, "dispatch_sha256": FPGA_DROM_SHA,
            "phase1_clocks": cycles, "microinstructions": count,
            "datapath_enables": dp_enables, "encoded_minimum_tick_sum": ticks,
            "fast_shift_words": fast, "memory_control_words": memory,
            "call_words": calls, "bus_wait_clocks": bus_wait,
            "speed_wait_clocks": speed_wait, "fpga_t_tick_samples": t_ticks,
            "next_address": "%04o" % previous, "calibrated": False,
            "note": "Observed FPGA clocks and encoded TIME fields, not historical elapsed time."}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("control", help="V117 JSON or FPGA CROM .dat file")
    parser.add_argument("--fpga-drom", help="matching FPGA DROM .dat file")
    parser.add_argument("trace", help="NDJSON observations, or - for stdin")
    args = parser.parse_args()
    try:
        if args.fpga_drom:
            control = fpga_rom(args.control, 4096, 27, FPGA_CROM_SHA)
            drom = fpga_rom(args.fpga_drom, 512, 9, FPGA_DROM_SHA)
            if args.trace == "-":
                result = replay_fpga(control, drom, sys.stdin)
            else:
                with open(args.trace, encoding="ascii") as stream:
                    result = replay_fpga(control, drom, stream)
            print(json.dumps(result, indent=2, sort_keys=True))
            return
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
        parser.exit(2, "p10perf-ks10-seq-v2: %s\n" % exc)


if __name__ == "__main__":
    main()
