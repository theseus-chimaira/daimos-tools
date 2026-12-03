"use strict";

// DEC-10-HGAA-D (May 1968), chapter 2. Nominal nanoseconds for
// unrestricted operation, code and E in the same 1 us core module,
// fast ACs. This is a declared historical configuration, not PCjs
// hardware timing. Unsupported paths are counted but never priced.
const fs = require("node:fs");
const crypto = require("node:crypto");
const floating = require("./p10perf-ka10-float-v2.cjs");
const half = 2 ** 18;

// The 1982 correction is deliberately not mixed into the 1968 model.
function transitions(word) {
    let count = 0, previous = 0;
    for (let i = 0; i < 36; ++i) {
        const bit = word % 2;
        if (bit !== previous) ++count;
        previous = bit;
        word = Math.floor(word / 2);
    }
    return count;
}

// DEC pp. 2-29--2-30. A failed divide is only given as a range
// (DIV 2.5--3 us, IDIV 3--3.5 us). Do not assign a point cost.
// The result stores distinguish failure even when DCK was already set.
function divisionCost(op, ea, stores) {
    const mode = op % 4;
    if (stores !== [2,2,1,3][mode]) return null;
    const base = op < 0o234 ? [16500,15700,17400,17400] :
        [16200,15400,17100,17100];
    return base[mode] - (ea < 16 ? [300,0,800,600][mode] : 0);
}

// DEC pp. 2-15--2-17. Use the actual before/after pointer values.
// Restrict to ordinary local pointers and non-truncated byte fields.
function byteCost(op, pointerAddress, before, after, dataAddress, indexWord = null) {
    if (before === null || after === null) return null;
    const p0 = Math.floor(before / 2 ** 30);
    const p = Math.floor(after / 2 ** 30);
    const size = Math.floor(after / 2 ** 24) % 64;
    if (size < 1 || size > 36 || p0 > 36 || p + size > 36 ||
        Math.floor(before / 2 ** 24) % 64 !== size)
        return null;
    const increment = op === 0o133 || op === 0o134 || op === 0o136;
    const wrap = increment && p0 < size;
    // Rollover across Y into X is deliberately not modeled.
    if (wrap && before % half === half - 1) return null;
    // Verify that the observed pointer update matches the manual.
    const expectedP = increment ? (wrap ? 36 - size : p0 - size) : p0;
    const low = before % (2 ** 30);
    if (after !== expectedP * 2 ** 30 + low + (wrap ? 1 : 0))
        return null;
    if (op === 0o133)
        return 2870 + (wrap ? 260 : 0) - (pointerAddress < 16 ? 540 : 0);
    // The local pointer's X field indexes the data word through a fast
    // accumulator. Use the actual index value observed during PCjs EA
    // decoding: a profiler must never fetch extra guest memory. Indirect
    // pointers and the unused high bit remain deliberately unpriced.
    const pointerIX = Math.floor(after / half) % 64;
    if (pointerIX >= 16) return null;
    const index = pointerIX;
    if (index && (!Number.isSafeInteger(indexWord) || indexWord < 0 ||
                  indexWord >= 2 ** 36)) return null;
    const resolved = (after % half + (index ? indexWord % half : 0)) % half;
    if (resolved !== dataAddress)
        return null;
    const deposit = op === 0o136 || op === 0o137;
    const base = [4240,4020,5290,4870][op - 0o134];
    // DEC C4/C5: one 280 ns index addition for the inner address chain.
    return base + 150 * (p + size) + (wrap ? 260 : 0) +
        (index ? 280 : 0) -
        (pointerAddress < 16 ? 340 : 0) -
        (dataAddress < 16 ? (deposit ? 540 : 340) : 0);
}

function cost(op, ac, ea, operand, coreRead, coreWrite) {
    // Subtract the documented savings when E addresses fast memory.
    // 2-11--2-12, 2-27--2-28.
    if (op >= 0o200 && op <= 0o217) {
        const mode = op % 4;
        const savings = ea < 16 ? [340,0,460,540][mode] : 0;
        return (op < 0o210 ? [2210,1360,2470,2760] :
            [2390,1540,2650,2940])[mode] - savings;
    }
    if (op >= 0o270 && op <= 0o277) {
        const mode = op % 4;
        const savings = ea < 16 ? [340,0,540,540][mode] : 0;
        return [2530,1680,3080,3080][mode] - savings;
    }
    // Zero-multiplier baselines, plus 130 ns per adjacent-bit
    // transition, including the sign and implicit zero below bit 35.
    // 2-28--2-29. Immediate operands are zero-extended effective addresses.
    if (op >= 0o220 && op <= 0o227) {
        const mode = op % 4;
        if (mode !== 1 && operand === null) return null;
        const base = op < 0o224 ? [8420,7570,9390,9390] :
            [8260,7410,9070,9070];
        const savings = ea < 16 ?
            (op < 0o224 ? [340,0,800,800] : [340,0,800,640])[mode] : 0;
        return base[mode] + 130 * transitions(mode === 1 ? ea : operand) - savings;
    }
    // DEC-10-HGAA-D pp. 2-25--2-26, 2-31--2-32. The
    // maintenance manual DEC-10-HMAA-D sections 4.4.1.1--2
    // selects direction by EA sign and exits SCT0 via SCT4 when
    // no shift is needed. Canonical zero takes the nonnegative
    // setup path with no 150 ns shift iterations. Retain the
    // existing restriction to canonical counts of magnitude <=255.
    if ([0o240,0o241,0o242,0o244,0o245,0o246].includes(op)) {
        const n = ea >= half / 2 ? ea - half : ea;
        if (Math.abs(n) > 255) return null;
        return (n >= 0 ? 1620 : 1460) + (op >= 0o244 ? 380 : 0) +
            150 * Math.abs(n);
    }
    // 2-3--2-9: halfword transfers. Preserving the other half
    // needs read/pause in memory mode; crossed halves take longer
    // only in the preserve basic and immediate forms.
    if (op >= 0o500 && op <= 0o577) {
        const mode = op % 4;
        const preserve = !(op & 0o30);
        const crossed = !!(op & 4);
        const base = preserve ?
            [crossed ? 2700 : 2350, crossed ? 1850 : 1500,2900,2760] :
            [2210,1360,2470,2760];
        const saving = ea < 16 ? [340,0,preserve ? 540 : 460,540][mode] : 0;
        return base[mode] - saving;
    }
    // 2-18--2-23: Boolean groups and their four modes.
    if (op >= 0o400 && op <= 0o477) {
        const mode = op % 4, group = op - mode;
        let base, saving;
        if (group === 0o400 || group === 0o474) {
            base = [1360,1360,2330,2330];
            saving = [0,0,460,460];
        } else if (group === 0o424 || group === 0o450) {
            base = [1500,1500,2470,2470];
            saving = [0,0,460,460];
        } else if (group === 0o414 || group === 0o460) {
            base = [2210,1360,2760,2760];
            saving = [340,0,540,540];
        } else {
            base = [0o410,0o440,0o454,0o470].includes(group) ?
                [2700,1850,3520,3520] : [2350,1500,2900,2900];
            saving = [340,0,540,540];
        }
        return base[mode] - (ea < 16 ? saving[mode] : 0);
    }
    // 2-13, 2-62--2-63. The observed stack access must be in
    // core; AC-only stack lists and POP AC,AC remain unsupported.
    if (op === 0o260 && coreWrite) return 3000;
    if (op === 0o261 && coreWrite) return 3850 - (ea < 16 ? 340 : 0);
    if (op === 0o262 && coreRead && ac !== ea)
        return 3930 - (ea < 16 ? 460 : 0);
    if (op === 0o263 && coreRead) return 2960;
    // 2-43--2-46, 2-48--2-52. Skip/jump outcomes have the same
    // published timing; direct/swapped test masks read memory.
    if (op >= 0o310 && op <= 0o317) return 2530 - (ea < 16 ? 340 : 0);
    if (op >= 0o330 && op <= 0o337) return 2390 - (ea < 16 ? 340 : 0);
    if ((op >= 0o350 && op <= 0o357) || (op >= 0o370 && op <= 0o377))
        return 2940 - (ea < 16 ? 540 : 0);
    if (op >= 0o600 && op <= 0o677)
        return (op & 0o10) ? 2700 - (ea < 16 ? 340 : 0) : 1850;
    // 2-55--2-61: simple subroutine calls.
    if (op === 0o265) return 1360; // JSP
    if (op === 0o264 && ea >= 16) return 2210; // JSR
    if (op === 0o266 && ea >= 16) return 2820; // JSA
    // 2-37--2-43 arithmetic tests and jumps; 2-50--2-51 control.
    if (op === 0o252 || op === 0o253 ||
        (op >= 0o300 && op <= 0o307) ||
        (op >= 0o320 && op <= 0o327) ||
        (op >= 0o340 && op <= 0o347) ||
        (op >= 0o360 && op <= 0o367)) return 1680;
    if ((op === 0o254 && ac === 0) || op === 0o255) return 1360;
    // EXCH has the same read/pause and result-store sequence as
    // MOVES, plus the 140 ns AC source access (C4/C5, pp. 2-9, 2-11).
    // The documented self-mode fast-E saving is 540 ns.
    if (op === 0o250) return 2900 - (ea < 16 ? 540 : 0);
    return null;
}

// C4/C5: instruction/indirect fetch, index, indirect test.
// An MA10 core request occupies the single module for 1000 ns,
// but supplies read data after 550 ns. KM10 fast memory is
// independent, with a 210 ns read access and no core-cycle delay.
// These state variables describe only the current address chain.
// A direct core fetch without indexing ends at 1000 ns; subtract
// that baseline before adding chapter 2 whole-instruction costs.
function addressStep(state, address, indexed, indirect) {
    let request = state.time + 170;
    const fast = address < 16;
    if (!fast) {
        request = Math.max(request, state.coreReady);
        state.coreReady = request + 1000;
    }
    state.time = request + (fast ? 210 : 550) + 170 +
        (indexed ? 280 : 0) + 90 + (indirect ? 0 : 20);
}

function attach(cpu, PDP10, sourceFiles) {
    const hash = crypto.createHash("sha256");
    for (const file of [__filename, require.resolve("./p10perf-ka10-float-v2.cjs"), ...sourceFiles])
        hash.update(fs.readFileSync(file));
    const model = hash.digest("hex");
    // Fixed-size counters, no per-instruction log. Numbers remain exact
    // within JS safe-integer range; reject any overflow.
    const counts = new Float64Array(512);
    const priced = new Float64Array(512);
    const ns = new Float64Array(512);
    let steps = 0, fetch = 0;
    const address = {time: 0, coreReady: 0};
    let invalid = false, terminal = false, operand = null, reading = false;
    let ea = 0, coreRead = false, coreWrite = false;
    let reads = 0, writes = 0, firstRead = null, secondRead = null;
    let firstReadAddr = -1, secondReadAddr = -1;
    let firstWriteAddr = -1, firstWrite = null, lastWriteAddr = -1;
    let byte = null, blt = null;
    let total = 0, known = 0, sum = 0, extra = 0;
    let byteExtra = 0, bltExtra = 0;
    const get = cpu.getOpcode;
    cpu.getOpcode = function() {
        const continuation = !!(this.regRA & PDP10.OPCODE.I_FIELD);
        if (!continuation) {
            steps = 0;
            address.time = 0;
            address.coreReady = 0;
            fetch = this.regXC >= 0 ? this.regXC : this.regPC;
            if (this.regXC >= 0 || byte) invalid = true;
        }
        const target = continuation ? this.regEA : fetch;
        ++steps;
        const result = get.call(this);
        const indexed = !!((this.regRA >> PDP10.OPCODE.X_SHIFT) & PDP10.OPCODE.X_MASK);
        if (byte && continuation && result >= 0)
            byte.indexWord = indexed ? this.regLA : null;
        // PCjs re-reads the byte pointer to enter phase 2. This
        // synthetic fetch is not a second architectural instruction;
        // chapter 2 byte times already cover the direct pointer path.
        if (!byte)
            addressStep(address, target, indexed,
                        !!(this.regRA & PDP10.OPCODE.I_FIELD));
        return result;
    };
    const read = cpu.readWord;
    cpu.readWord = function(address) {
        const value = read.call(this, address);
        if (reading) {
            if (reads === 0) { firstRead = value; firstReadAddr = address; }
            if (reads === 1) { secondRead = value; secondReadAddr = address; }
            ++reads;
            if (address === ea) operand = value;
            if (address >= 16) coreRead = true;
        }
        return value;
    };
    const write = cpu.writeWord;
    cpu.writeWord = function(address, value) {
        if (reading) {
            if (!writes) {
                firstWriteAddr = address;
                firstWrite = value;
            }
            lastWriteAddr = address;
            ++writes;
            if (address >= 16) coreWrite = true;
        }
        return write.call(this, address, value);
    };
    function record(op, value, extraSteps) {
        ++total;
        ++counts[op];
        extra += extraSteps;
        if (value !== null) {
            ++known;
            ++priced[op];
            ns[op] += value;
            sum += value;
        }
    }
    const decode = cpu.opDecode;
    cpu.opDecode = function(encoded) {
        const op = Math.floor(encoded / 16), ac = encoded % 16;
        const user = !!(this.regPS & PDP10.PSFLAG.USERF);
        const initialBIS = !!(this.regPS & PDP10.PSFLAG.BIS);
        const originalWord = this.regOP;
        const pointer = this.regBP;
        ea = this.regEA;
        operand = firstRead = secondRead = firstWrite = null;
        reads = writes = 0;
        firstReadAddr = secondReadAddr = firstWriteAddr = lastWriteAddr = -1;
        coreRead = coreWrite = false;
        reading = true;
        try { decode(encoded); } finally { reading = false; }

        if (blt && (op !== 0o251 || fetch !== blt.fetch ||
                    originalWord !== blt.word || ea !== blt.end))
            invalid = true;
        if (byte && (op !== byte.op || pointer !== byte.after))
            invalid = true;
        if (op === 0o254 && ac === 4 && !user) {
            terminal = true;
            extra += steps - 1;
            return;
        }

        // Two PCjs decode phases for LDB/DPB and increment forms.
        if (op >= 0o134 && op <= 0o137) {
            if (pointer < 0) {
                if (byte || this.regBP < 0) invalid = true;
                byte = {op, ea, before: firstRead, after: this.regBP,
                    steps, addressNs: address.time - 1000,
                    supported: !user && fetch >= 16 && !initialBIS};
                return;
            }
            if (!byte || this.regBP >= 0) {
                invalid = true;
                return;
            }
            let value = byte.supported && !user && steps === byte.steps + 1 ?
                byteCost(op, byte.ea, byte.before, pointer, ea,
                         byte.indexWord) : null;
            if (value !== null) value += byte.addressNs;
            ++byteExtra;
            record(op, value, steps - 1);
            byte = null;
            return;
        }

        // PCjs single-steps BLT one transfer at a time, rewinding PC
        // between transfers. Count observed read/write pairs, not
        // re-fetches, and charge the documented startup once.
        if (op === 0o251) {
            const src = firstRead === null ? -1 : Math.floor(firstRead / half);
            const dst = firstRead === null ? -1 : firstRead % half;
            const done = dst >= ea;
            // An indexed (but not indirect) BLT has the ordinary startup
            // plus one outer EA index surcharge. The final EA is observed
            // on every repeated PCjs step, so changing EA invalidates the
            // architectural grouping instead of silently pricing it.
            const direct = Math.floor(originalWord / (2 ** 22)) % 2 === 0;
            if (!blt) {
                blt = {fetch, word: originalWord, end: ea,
                    sum: 970 + address.time - 1000,
                    steps: 0, n: 0, next: firstRead,
                    supported: direct && !user && fetch >= 16 && dst <= ea};
            }
            if (blt.next !== firstRead || reads !== 2 ||
                secondReadAddr !== src || firstWriteAddr !== dst ||
                writes !== (done ? 1 : 2) ||
                (!done && lastWriteAddr !== ac) ||
                (!done && this.regPC !== fetch)) invalid = true;
            if (src < 0 || dst < 0 || (src < 16 && dst < 16) ||
                src === ac || dst === ac || dst === fetch || user)
                blt.supported = false;
            blt.sum += src < 16 ? 2260 : 2610;
            blt.steps += steps;
            ++blt.n;
            blt.next = ((src + 1) % half) * half + (dst + 1) % half;
            if (done) {
                bltExtra += blt.n - 1;
                record(op, blt.supported ? blt.sum : null, blt.steps - 1);
                blt = null;
            }
            return;
        }

        let value = null;
        if (!user && fetch >= 16) {
            if (op >= 0o230 && op <= 0o237)
                value = divisionCost(op, ea, writes);
            else if (op === 0o133)
                value = byteCost(op, ea, firstRead, firstWrite, -1);
            else if (op === 0o243) {
                // DEC 2-56: 2.19 us + 0.20 us per leading zero
                // modulo 18. Verify the actual source and result.
                if (reads === 1 && firstReadAddr === ac && writes === 1 &&
                    firstWriteAddr === (ac + 1) % 16) {
                    let n = 0, w = firstRead;
                    if (w) {
                        while (w < 2 ** 35) { w *= 2; ++n; }
                    }
                    if (firstWrite === n &&
                        this.regPC === (firstRead ? ea : (fetch + 1) % half))
                        value = 2190 + 200 * (n % 18);
                }
            } else if (op === 0o267) {
                // DEC 2-61: JRA reads the address in AC left, not E.
                // Keep fast-memory restore sources unpriced until
                // their correction is independently established.
                if (reads === 2 && firstReadAddr === ac &&
                    secondReadAddr === Math.floor(firstRead / half) &&
                    secondReadAddr >= 16 && writes === 1 &&
                    firstWriteAddr === ac && firstWrite === secondRead &&
                    this.regPC === ea)
                    value = 2920;
            }
            else if (op === 0o132) {
                if (reads === 1 && writes === 1 && firstReadAddr === ac &&
                    firstWriteAddr === ac)
                    value = floating.scaleCost(ea, firstRead, firstWrite);
            } else if (op >= 0o140 && op <= 0o177) {
                const mode = op & 7, dest = mode & 3;
                const immediate = mode === 5;
                const inputOK = immediate ?
                    reads === 1 && firstReadAddr === ac :
                    reads === 2 && firstReadAddr === ea && secondReadAddr === ac;
                const outputOK = writes === (dest === 3 ? 2 : 1) &&
                    firstWriteAddr === (dest === 2 ? ea : ac) &&
                    lastWriteAddr === (dest >= 2 ? ea : ac);
                if (inputOK && outputOK)
                    value = floating.arithmeticCost(op, ea,
                        immediate ? firstRead : secondRead,
                        immediate ? ea * half : firstRead, firstWrite);
            } else
                value = cost(op, ac, ea, operand, coreRead, coreWrite);
            if (value !== null) value += address.time - 1000;
        }
        record(op, value, steps - 1);
        if (op === 0o256 || op < 0o100) invalid = true;
    };
    const irq = cpu.checkInterrupts;
    cpu.checkInterrupts = function() {
        const result = irq.call(this);
        if (result) invalid = true;
        return result;
    };
    return function finish(reason, cycles) {
        if (reason !== "HALT" || invalid || !terminal || byte || blt ||
            total + extra + 1 !== cycles ||
            ![total, known, sum, extra, byteExtra, bltExtra].every(Number.isSafeInteger)) {
            console.error("\nP10PERF_KA_V2 unavailable");
            return;
        }
        console.error("\nP10PERF_KA_V2", model, total, known, sum, extra, byteExtra, bltExtra);
        for (let op = 0; op < 512; ++op)
            if (counts[op]) console.error("P10PERF_KA_OP_V2",
                op.toString(8).padStart(3, "0"), counts[op], priced[op], ns[op]);
        console.error("P10PERF_KA_END_V2");
    };
}

module.exports = {attach, cost, transitions, addressStep, divisionCost, byteCost};
