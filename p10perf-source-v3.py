#!/usr/bin/env python3
"""Extract timing evidence from locally supplied DEC assembled listings.

No diagnostic execution, automatic download, or implied elapsed-time model.
The source is supplied by the caller; generated tables are not bundled.
"""
import argparse
import collections
import hashlib
import html
import json
from pathlib import Path
import re
import sys

MASK18 = (1 << 18) - 1
ENTRY = re.compile(r"^\s*\d+\t([0-7]{6})\t(.*)$")
HALVES = re.compile(r"([0-7]{6})\t([0-7]{6})(?:\t|$)")
# MACRO-10 emits a distinct P,S,I,X,Y layout for byte pointers.
# The two-digit first field is not a zero-padded 9-bit opcode.
BYTE_POINTER = re.compile(
    r"([0-7]{2}) ([0-7]{2}) ([01]) ([0-7]{2}) ([0-7]{6})\s*(?:\t|$)")
INSTRUCTION = re.compile(
    r"([0-7]{3}) ([0-7]{2}) ([01]) ([0-7]{2}) ([0-7]{6})\s*(?:\t|$)")
CHARACTERS = re.compile(r"([0-7]{3}(?: [0-7]{3}){4})\s*(?:\t|$)")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def listing_word(text):
    """Decode MACRO-10 words, instructions, byte pointers and ASCIZ."""
    m = HALVES.match(text)
    if m:
        return int(m[1] + m[2], 8)
    m = BYTE_POINTER.match(text)
    if m:
        pos, size, indirect, index, address = map(lambda x: int(x, 8), m.groups())
        require(index < 16, "invalid byte-pointer index")
        return (pos << 30) | (size << 24) | (indirect << 22) | (index << 18) | address
    m = INSTRUCTION.match(text)
    if m:
        op, ac, indirect, index, address = map(lambda x: int(x, 8), m.groups())
        require(op < 512 and ac < 16 and index < 16,
                "invalid instruction field")
        return (op << 27) | (ac << 23) | (indirect << 22) | (index << 18) | address
    m = CHARACTERS.match(text)
    if m:
        word = 0
        for char in m[1].split():
            value = int(char, 8)
            require(value < 128, "invalid 7-bit character")
            word = (word << 7) | value
        return word << 1
    return None


def source_address(text, label):
    matches = re.findall(r"^\s*\d+\t([0-7]{6})\t[^\n]*?\b" +
                         re.escape(label) + r":", text, re.M)
    require(len(matches) == 1, "missing or ambiguous label " + label)
    return int(matches[0], 8)


def octword(word):
    return "%012o" % word


def dskfa(text):
    """Follow the actual eight-word timing records, not macro comments."""
    require("DSKFAA0 DECSYSTEM 2020" in text and "DSKFAM" in text,
            "not a DSKFAA0 listing")
    start = source_address(text, "TABLE")
    end = source_address(text, "ENDSLD")
    cache = source_address(text, "CACHE")
    # CODE's source label defines a constant; the BLOCK line has its address.
    codes = re.findall(r"^\s*\d+\t([0-7]{6})\t+BLOCK\tLENGTH\b", text, re.M)
    require(len(codes) == 1, "missing or ambiguous CODE block")
    code = int(codes[0], 8)
    require(start < end <= cache < code < cache + 512, "invalid diagnostic layout")
    memory = {}
    for line in text.splitlines():
        m = ENTRY.match(line)
        if not m:
            continue
        address = int(m[1], 8)
        if not (start <= address < end or cache <= address < code):
            continue
        word = listing_word(m[2])
        if word is None:
            continue
        require(address not in memory or memory[address] == word,
                "conflicting listing word at %06o" % address)
        memory[address] = word

    def read(address):
        require(address in memory, "missing listing word at %06o" % address)
        return memory[address]

    def message(address, limit):
        chars = []
        while address < limit:
            word = read(address)
            for shift in (29, 22, 15, 8, 1):
                char = (word >> shift) & 127
                if not char:
                    return "".join(chars)
                require(32 <= char < 127, "invalid diagnostic message")
                chars.append(chr(char))
            address += 1
        raise ValueError("unterminated diagnostic message")

    entries = []
    measurements = {}
    address = start
    printed = 0
    while address:
        require(start <= address and address + 8 <= end,
                "table link outside timing table")
        words = [read(address + offset) for offset in range(8)]
        control = words[7] >> 18
        nxt = words[7] & MASK18
        require(not nxt or address + 8 <= nxt < end, "invalid table link")
        require(control & ~0o400777 == 0, "unknown timing control bits")
        require(words[3] >> 18 == 0, "nonzero initial timing datum")
        msgaddr = words[3] & MASK18
        title = None
        case = None
        if msgaddr:
            require(address + 8 <= msgaddr < (nxt or end),
                    "message pointer outside entry")
            msg = message(msgaddr, nxt or end)
            m = re.fullmatch(r"(\d+) - (.+)", msg.strip())
            require(m is not None, "invalid numbered message")
            printed += 1
            require(int(m[1]) == printed, "nonconsecutive diagnostic case")
            case, title = printed, m[2]
        corrections = []
        for word in words[4:7]:
            if word == 0:
                continue
            target = word & MASK18
            sign = word >> 18
            require(sign in (0, MASK18), "invalid correction sign")
            require(target in measurements or target == address + 3,
                    "correction references an unmeasured entry")
            corrections.append({
                "measurement_address": "%06o" % target,
                "sign": -1 if sign else 1,
            })
        instructions = [octword(w) for w in words[:3] if w]
        require(bool(instructions), "empty timed group")
        row = {
            "entry_address": "%06o" % address,
            "measurement_address": "%06o" % (address + 3),
            "case": case, "message": title,
            "words": instructions, "corrections": corrections,
            # DSKFA START lines 731--733: SKIPN CSHFLG skips
            # the 512-word setting only when cache is inhibited.
            "groups_per_loop": {
                "cache_allowed": (cache + 512 - code + len(instructions) - 1) // len(instructions),
                "cache_inhibited": (cache + 2000 - code + len(instructions) - 1) // len(instructions),
            },
            "divisor": (control & 0o777) or 1,
            "user_flag": bool(control & 0o400000),
        }
        entries.append(row)
        measurements[address + 3] = row
        address = nxt
    require(len(entries) == 125 and printed == 123,
            "unexpected DSKFAA0 table size")
    return {
        "schema": "p10perf-dskfaa0-v3",
        "table_address": "%06o" % start,
        "code_address": "%06o" % code,
        "cache_area_address": "%06o" % cache,
        "entries": entries,
        "listed_operand_words": {
            "%06o" % a: octword(w) for a, w in sorted(memory.items()) if cache <= a < code
        },
        "note": "Listed initial words only; not a runtime memory snapshot. "
                "SETRUN rewrites Y=1 to the generated instruction address plus one.",
    }


def fields(word, width, first, last):
    """Extract an inclusive field with DEC bit numbering (MSB is bit 0)."""
    return (word >> (width - 1 - last)) & ((1 << (last - first + 1)) - 1)


def microcode(text, machine):
    """Read assembled control and dispatch words, including encoded TIME."""
    # The archive wraps each listing page in PRE. Unescape only those pages.
    if re.search(r"<PRE>", text, re.I):
        text = "\n".join(html.unescape(page) for page in
                         re.findall(r"<PRE>(.*?)</PRE>", text, re.I | re.S))
    ks = machine == "ks10"
    require(("KS10 MICROCODE" if ks else "KL10") in text.upper(),
            "listing does not identify the selected processor")
    # The listings themselves document these fields. Do not silently use
    # a different microassembler layout.
    require(re.search(r"T/=<69:71>" if ks else r"TIME/=<54:55>", text),
            "unrecognized timing field definition")
    control, dispatch = {}, {}
    for line in text.splitlines():
        m = re.match(r"^([UD]) ([0-7]{4}),\s*(.*?)\s*(?:;.*)?$", line)
        if not m:
            continue
        kind, address, payload = m.groups()
        address = int(address, 8)
        groups = payload.split(",")
        n = (9 if ks else 7) if kind == "U" else (3 if ks else 2)
        require(len(groups) == n and all(re.fullmatch(r"[0-7]{4}", g)
                                       for g in groups),
                "invalid assembled %s row at %04o" % (kind, address))
        word = int("".join(groups), 8)
        width = 12 * n
        table = control if kind == "U" else dispatch
        require(address not in table and address < (2048 if kind == "U" else 512),
                "duplicate or out-of-range microcode address")
        row = {"word": "%0*o" % (n * 4, word)}
        if kind == "U":
            time = fields(word, width, 69, 71) if ks else fields(word, width, 54, 55)
            require(time <= 3, "unknown encoded TIME value")
            row.update(minimum_ticks=2 + time,
                       next_field="%04o" % fields(word, width, 0 if ks else 1, 11),
                       dispatch_field=fields(word, width, 57, 62) if ks
                                      else fields(word, width, 67, 71),
                       skip_cond_field=fields(word, width, 63, 68) if ks
                                       else fields(word, width, 60, 65),
                       memory_field=fields(word, width, 76, 76) if ks
                                    else fields(word, width, 56, 59))
        else:
            row.update(entry_field="%04o" % fields(word, width, 12 if ks else 14, 23),
                       operand_field=fields(word, width, 2, 5) if ks
                                     else fields(word, width, 0, 2),
                       result_field=fields(word, width, 8, 11) if ks
                                    else fields(word, width, 3, 5))
        table[address] = row
    require(len(dispatch) == 512 and 0 < len(control) <= 2048,
            "incomplete dispatch or empty control listing")
    counts = collections.Counter(row["minimum_ticks"] for row in control.values())
    return {
        "schema": "p10perf-microcode-v1", "machine": machine,
        "control_words": len(control), "dispatch_words": len(dispatch),
        "minimum_tick_histogram": dict(sorted(counts.items())),
        "control": {"%04o" % a: r for a, r in sorted(control.items())},
        "dispatch": {"%03o" % a: r for a, r in sorted(dispatch.items())},
        "note": "Encoded minimum ticks only. Next/entry fields are raw "
                "fields, not resolved dynamic successors. Memory waits, "
                "special clock conditions and executed paths are not modeled.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    d = sub.add_parser("dskfa", help="extract original DSKFAA0 timing fixtures")
    d.add_argument("listing")
    m = sub.add_parser("microcode", help="decode assembled KS10/KL10 listings")
    m.add_argument("--machine", choices=("ks10", "kl10"), required=True)
    m.add_argument("listing")
    m.add_argument("--summary", action="store_true", help="omit per-word records")
    args = parser.parse_args()
    try:
        raw = Path(args.listing).read_bytes()
        text = raw.decode("latin1")
        if args.command == "dskfa":
            result = dskfa(text)
        else:
            result = microcode(text, args.machine)
            if args.summary:
                del result["control"]
                del result["dispatch"]
        result["source_sha256"] = hashlib.sha256(raw).hexdigest()
        print(json.dumps(result, indent=2, sort_keys=True))
    except (OSError, ValueError) as exc:
        parser.exit(2, "p10perf-source-v3: %s\n" % exc)


if __name__ == "__main__":
    main()
