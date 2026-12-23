#!/usr/bin/env python3
"""Run the KA10 FPGA core through the existing p10run batch protocol.

The original 161C testbench memory is not MA10. Do not emit a qualified
P10PERF timing profile from this adapter.
"""
import argparse
from collections import Counter
import hashlib
import os
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--batch", type=Path, required=True)
    parser.add_argument("--memory", choices=("ma10", "161c"),
                        help="require the selected installed memory model")
    args = parser.parse_args()
    try:
        # Reuse the canonical absolute DXR and batch request decoder.
        root = Path(__file__).resolve().parent
        common = root / "p10perf-ks10-rtl-batch.py"
        if not common.is_file():
            common = root / "p10perf-ks10-rtl-batch"
        request = runpy.run_path(str(common))["request"]
        base, entry, budget, addresses, words, bss = request(args.batch)
        endcode = base + len(words)
        endimage = endcode + bss
        if endimage > 16384 or any(a >= 16384 for a in addresses):
            raise ValueError("outside original 16K memory")
        if args.memory:
            model_root = Path(os.environ.get("P10PERF_KA_RTL_ROOT",
                str(root.parent / "share/daimos-tools/ka10-rtl")))
            build = (model_root / args.memory).resolve()
        else:
            build = Path(os.environ["P10PERF_KA_RTL_BUILD"]).resolve()
        binary = build / "obj/Vka10_batch"
        memory_file = build / "memory"
        memory = memory_file.read_text(encoding="ascii").strip()
        if args.memory and memory != args.memory:
            raise ValueError("wrong KA10 reference memory model")
        tags = {"161c": ("161C", "KA10_RTL_161C"),
                "ma10": ("MA10-EXPERIMENTAL", "KA10_RTL_MA10_EXPERIMENTAL")}
        label, tag = tags[memory]
        source_id = (build / "model").read_text(encoding="ascii").strip()
        if not re.fullmatch(r"[a-f0-9]{64}", source_id):
            raise ValueError("invalid RTL model identity")
        digest = hashlib.sha256(source_id.encode("ascii"))
        for path in (Path(__file__).resolve(), common, binary):
            with path.open("rb") as stream:
                for block in iter(lambda: stream.read(65536), b""):
                    digest.update(block)
        model = digest.hexdigest()
        tmp = Path(os.environ.get("TMPDIR") or Path.home() / "tmp")
        tmp.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="ka10-rtl-guest.", dir=tmp) as path:
            d = Path(path)
            fixture = d / "guest.mem"
            with fixture.open("w", encoding="ascii") as out:
                out.write("@%x\n" % base)
                for word in words:
                    out.write("%09x\n" % word)
            examine = d / "examine"
            examine.write_text("".join("%o\n" % a for a in addresses), encoding="ascii")
            # p10run owns the wall deadline and complete process group.
            # The guest instruction budget remains enforced by the RTL.
            result = subprocess.run([str(binary), "+fixture="+str(fixture),
                                     "+examine="+str(examine), "+entry=%d" % entry,
                                     "+base=%d" % base, "+endcode=%d" % endcode,
                                     "+endimage=%d" % endimage,
                                     "+budget=%d" % budget], cwd=d, capture_output=True,
                                    text=True)
        if result.returncode:
            raise ValueError("RTL rejected guest: " + (result.stdout+result.stderr)[-2000:])
        lines = result.stdout.splitlines()
        records = [line for line in lines if line.startswith("P10RUN_")]
        if len(records) != len(addresses)+1:
            raise ValueError("incomplete RTL readback")
        stop = re.fullmatch(r"P10RUN_STOP_V1 (HALT|STEP_LIMIT) ([0-7]{6}) ([0-9]+)", records[0])
        if (not stop or not 1 <= int(stop[3]) <= budget or
                (stop[1] == "HALT" and not 0o20 <= int(stop[2], 8) < 0o40000) or
                (stop[1] == "STEP_LIMIT" and int(stop[3]) != budget)):
            raise ValueError("invalid RTL stop")
        for i, address in enumerate(addresses):
            if not re.fullmatch(r"P10RUN_WORD_V1 %d %06o [0-7]{12}" % (i,address), records[i+1]):
                raise ValueError("invalid RTL readback")
        # Keep exploratory model ticks outside the qualified P10PERF schema.
        rows = [line for line in lines if line.startswith("KA10_RTL_INTERVAL ")]
        total = [line for line in lines if line.startswith(tag + " ")]
        matches = [re.fullmatch(r"KA10_RTL_INTERVAL ([0-7]{6}) ([0-7]{3}) ([0-9]+)", r) for r in rows]
        summary = re.fullmatch(tag + r" ([0-9]+) ([0-9]+)", total[0]) if len(total)==1 else None
        # A failed ordinary fetch has an IT1 response but no core grant.
        # Admit a faulting PC only with an observed zero-response
        # fault and the corresponding actual PI or monitor UUO entry.
        faults = [line for line in lines if line.startswith("KA10_RTL_IFETCH_FAULT ")]
        fault = re.fullmatch(r"KA10_RTL_IFETCH_FAULT ([0-7]{6})\s+(PROTECTION|NXM)\s+(PI|UUO) ([0-9]+)", faults[0]) if len(faults) == 1 else None
        if faults and (not fault or int(fault[4]) == 0):
            raise ValueError("invalid instruction fetch fault")
        # Monitor UUO consumes a guest slot, but its trap entry is
        # not an ordinary instruction interval or opcode fetch cost.
        uuo_entries = [line for line in lines if line.startswith("KA10_RTL_UUO_ENTRY ")]
        uuo_fetch = [line for line in lines if line.startswith("KA10_RTL_UUO_FETCH ")]
        def uuo_rows(records, kind):
            parsed = []
            for line in records:
                row = re.fullmatch(r"KA10_RTL_UUO_" + kind +
                                   r" ([0-7]{6}) (000041|000061) ([0-7]{3}) ([0-9]+)", line)
                if (not row or not (0o20 <= int(row[1], 8) < 0o400000 or
                        fault and fault[1] == row[1] and fault[3] == "UUO" and row[3] == "000") or
                        not (int(row[3], 8) <= 0o127 or row[3] in ("254", "700")) or
                        int(row[2], 8) != (0o61 if 0o100 <= int(row[3], 8) <= 0o127 else 0o41) or
                        int(row[4]) == 0):
                    raise ValueError("invalid monitor UUO record")
                parsed.append(row.groups()[:3])
            return parsed
        traps = uuo_rows(uuo_entries, "ENTRY")
        if memory == "ma10":
            measured_traps = uuo_rows(uuo_fetch, "FETCH")
            if measured_traps != (traps[:len(measured_traps)] if fault else traps):
                raise ValueError("inconsistent monitor UUO fetch intervals")
        elif uuo_fetch:
            raise ValueError("unexpected monitor UUO fetch intervals")
        expected = int(stop[3]) - (stop[1] == "HALT") - len(traps)
        if (not summary or not all(matches) or len(rows) != expected or
                int(summary[1]) != len(rows) or
                any(int(m[3]) == 0 for m in matches) or
                sum(int(m[3]) for m in matches) != int(summary[2])):
            raise ValueError("inconsistent RTL intervals")
        pi_entries = [line for line in lines if line.startswith("KA10_RTL_PI_ENTRY ")]
        pi_fetch = [line for line in lines if line.startswith("KA10_RTL_PI_FETCH ")]
        def pi_rows(records, kind):
            parsed = []
            for line in records:
                row = re.fullmatch(r"KA10_RTL_PI_" + kind +
                                   r" ([0-7]{6}) ([0-7]{6}) ([0-9]+)", line)
                if (not row or not (0o20 <= int(row[1], 8) < 0o400000 or
                        fault and fault[1] == row[1] and fault[3] == "PI") or
                        int(row[2], 8) not in range(0o42, 0o57, 2) or int(row[3]) == 0):
                    raise ValueError("invalid PI entry record")
                parsed.append(row.groups()[:2])
            return parsed
        entries = pi_rows(pi_entries, "ENTRY")
        if fault:
            if fault[3] == "UUO":
                if sum(pc == fault[1] and vector == "000041" and op == "000"
                       for pc, vector, op in traps) != 1:
                    raise ValueError("missing instruction fetch UUO")
            elif sum(pc == fault[1] for pc, _ in entries) != 1:
                raise ValueError("missing instruction fetch PI")
        # Ordinary core execution can now use low memory, including
        # vector addresses. Attribute a vector interval to its observed
        # entry, never to the PC alone.
        vector_intervals = {kind: [] for kind in ("UUO_ENTRY", "PI_ENTRY", "PI_OVERFLOW")}
        vector_tags = tuple("KA10_RTL_" + kind + " " for kind in vector_intervals)
        pending_vector = None
        for line in lines:
            if line.startswith(vector_tags):
                fields = line.split()
                if pending_vector is not None or len(fields) < 3:
                    raise ValueError("invalid vector entry sequence")
                pending_vector = (fields[0][len("KA10_RTL_"):], fields[2])
            elif pending_vector is not None and line.startswith("KA10_RTL_INTERVAL "):
                fields = line.split()
                vector_kind, vector_pc = pending_vector
                if fields[1] != vector_pc:
                    raise ValueError("vector entry without matching interval")
                vector_intervals[vector_kind].append((fields[1], fields[2]))
                pending_vector = None
        if pending_vector is not None:
            raise ValueError("missing vector interval")
        uuo_vectors = [pc for pc, op in vector_intervals["UUO_ENTRY"] if op == "264"]
        if uuo_vectors != [v for _, v, _ in traps]:
            raise ValueError("inconsistent monitor UUO vector intervals")
        overflows = [line for line in lines if line.startswith("KA10_RTL_PI_OVERFLOW ")]
        odd_vectors = []
        for line in overflows:
            row = re.fullmatch(r"KA10_RTL_PI_OVERFLOW ([0-7]{6}) ([0-7]{6}) ([0-9]+)", line)
            if not row or int(row[3]) == 0 or int(row[2], 8) not in range(0o43, 0o60, 2):
                raise ValueError("invalid PI overflow record")
            even = "%06o" % (int(row[2], 8) - 1)
            if (row[1], even) not in entries or not any(a[1] == even and a[2] == "700" and
                    b[1] == row[2] and b[2] == "264" and a[3] == row[3]
                    for a, b in zip(matches, matches[1:])):
                raise ValueError("inconsistent PI overflow sequence")
            odd_vectors.append(row[2])
        if [pc for pc, op in vector_intervals["PI_OVERFLOW"] if op == "264"] != odd_vectors:
            raise ValueError("inconsistent odd PI vector intervals")
        vector_rows = [pc for pc, _ in vector_intervals["PI_ENTRY"]]
        if [v for _, v in entries] != vector_rows:
            raise ValueError("inconsistent PI vector intervals")
        if memory == "ma10":
            measured_entries = pi_rows(pi_fetch, "FETCH")
            if measured_entries != (entries[:len(measured_entries)] if fault else entries):
                raise ValueError("inconsistent PI fetch intervals")
        elif pi_fetch:
            raise ValueError("unexpected PI fetch intervals")
        fetch = [line for line in lines if line.startswith("KA10_RTL_FETCH_")]
        if memory == "ma10" and not fault:
            header = re.fullmatch(r"KA10_RTL_FETCH_TOTAL ([0-9]+) ([0-9]+)",
                                  fetch[0]) if fetch else None
            expected_ops = Counter(m[2] for m in matches[:int(stop[3])-1-len(traps)])
            actual_ops = {}
            grant_ticks = 0
            for line in fetch[1:]:
                row = re.fullmatch(r"KA10_RTL_FETCH_OP ([0-7]{3}) ([0-9]+) ([0-9]+)", line)
                if not row or row[1] in actual_ops or not 0 < int(row[2]) <= int(row[3]):
                    raise ValueError("invalid MA10 fetch aggregate")
                actual_ops[row[1]] = int(row[2])
                grant_ticks += int(row[3])
            if (not header or int(header[1]) != int(stop[3])-1-len(traps) or
                    int(header[2]) != grant_ticks or expected_ops != actual_ops):
                raise ValueError("inconsistent MA10 fetch aggregate")
        elif fetch:
            raise ValueError("unexpected MA10 fetch aggregate")
        print("\n".join(records))
        print("KA10_RTL_MODEL", model, label, "20ns", file=sys.stderr)
        # A missing grant invalidates grant-based timing for the whole
        # guest, while observed IT0/IT1 intervals remain experimental.
        if fault:
            pi_fetch = []
            uuo_fetch = []
        print("\n".join([*rows, *total, *fetch, *pi_entries, *pi_fetch, *overflows, *uuo_entries, *uuo_fetch, *faults]), file=sys.stderr)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
        parser.exit(125, "p10perf-ka10-rtl-batch: %s\n" % exc)


if __name__ == "__main__":
    main()
