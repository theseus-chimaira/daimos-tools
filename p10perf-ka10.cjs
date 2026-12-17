"use strict";

// DEC-10-HGAA-D (May 1968), chapter 2. Nominal nanoseconds for
// unrestricted operation, code and E in the same 1 us core module,
// fast ACs. This is a declared historical configuration, not PCjs
// hardware timing. Unsupported paths are counted but never priced.
const fs = require("node:fs");
const crypto = require("node:crypto");
const floating = require("./p10perf-ka10-float.cjs");
const half = 2 ** 18;
// DEC-10-HGAA-D, C5 Chart 1; nanoseconds including cable delay.
const MA10 = Object.freeze({cycle: 1000, read: 550, write: 200});
const KM10 = Object.freeze({read: 210, write: 210});
const fetchSetup = 170;
// C5 read/pause CPU store path; the effective MA10 release delay
// is derived from chapter 2 MOVES (2760 ns), not an internal CMC
// pulse measurement. It includes the residual wait for the next fetch.
const pauseStore = 260;
const pauseRelease = 660;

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

function legacyCost(op, ac, ea, operand, coreRead, coreWrite) {
    // Subtract the documented savings when E addresses fast memory.
    // 2-11--2-12, 2-27--2-28.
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
    // 2-13, 2-62--2-63. The observed stack access must be in
    // core; AC-only stack lists and POP AC,AC remain unsupported.
    if (op === 0o260 && coreWrite) return 3000;
    if (op === 0o261 && coreWrite) return 3850 - (ea < 16 ? 340 : 0);
    if (op === 0o262 && coreRead && ac !== ea)
        return 3930 - (ea < 16 ? 460 : 0);
    if (op === 0o263 && coreRead) return 2960;
    // 2-55--2-61: simple subroutine calls.
    if (op === 0o265) return 1360; // JSP
    if (op === 0o264 && ea >= 16) return 2210; // JSR
    if (op === 0o266 && ea >= 16) return 2820; // JSA
    // 2-50--2-51 control.
    if ((op === 0o254 && ac === 0) || op === 0o255) return 1360;
    return null;
}

// C4/C5: instruction/indirect fetch, index, indirect test.
// An MA10 core request occupies the single module for 1000 ns,
// but supplies read data after 550 ns. KM10 fast memory is
// independent, with a 210 ns read access and no core-cycle delay.
// These state variables describe only the current address chain.
// A direct core fetch without indexing ends at 1000 ns; subtract
// that baseline before adding chapter 2 whole-instruction costs.
function memoryAccess(state, address, write) {
    const access = write ? "write" : "read";
    if (address < 16) {
        state.time += KM10[access];
    } else {
        const request = Math.max(state.time, state.coreReady);
        state.coreReady = request + MA10.cycle;
        state.time = request + MA10[access];
    }
}

// C4/C5: RD+WR holds the destructive-read cycle until the CPU
// returns modified data. MA10 maintenance manual sections 4.4-4.5
// describe PSE SYNC + PROC RS gating T5 through T7. KM10 has no
// core restore phase. These helpers model the nominal CPU-visible
// interval, not the internal timing of the CMC pulses.
function readPause(state, address) {
    state.time += 260;
    memoryAccess(state, address, false);
    if (address >= 16) state.coreReady = Infinity;
    state.time += 160;
}

function writeRestart(state, address) {
    if (address >= 16) {
        if (state.coreReady !== Infinity) throw Error("MA10 restart without pause");
        state.coreReady = state.time + pauseRelease;
    }
    state.time += pauseStore;
}

function addressStep(state, address, indexed, indirect) {
    state.time += fetchSetup;
    memoryAccess(state, address, false);
    state.time += 170 + (indexed ? 280 : 0) + 90 + (indirect ? 0 : 20);
}

const directAddress = {time: 0, coreReady: 0};
addressStep(directAddress, 16, false, false);
Object.freeze(directAddress);

// C4/C5 ordinary scalar data fetch, execution and store. Keep the
// actual address-chain bank occupancy, including held read/pause
// cycles. Fast AC register paths
// in C4/C5 are distinct from an operand addressed through KM10.
function scalarStageCost(op, ea, address) {
    const mode = op % 4;
    const move = op >= 0o200 && op <= 0o217;
    const arithmetic = op >= 0o270 && op <= 0o277;
    const exchange = op === 0o250;
    const count = (op >= 0o350 && op <= 0o357) ||
        (op >= 0o370 && op <= 0o377);
    const halfword = op >= 0o500 && op <= 0o577;
    const boolean = op >= 0o400 && op <= 0o477;
    const compare = (op >= 0o300 && op <= 0o347) ||
        (op >= 0o360 && op <= 0o367) || op === 0o252 || op === 0o253;
    const test = op >= 0o600 && op <= 0o677;
    if (!move && !arithmetic && !exchange && !count &&
        !halfword && !boolean && !compare && !test) return null;
    let paused = exchange || count || (move && mode === 3) ||
        (arithmetic && mode >= 2);
    let operandRead = mode === 0;
    let acRead = arithmetic || exchange || (move && mode === 2);
    let store = mode === 2;
    let execute = arithmetic || count || (move && op >= 0o210) ? 450 : 270;
    let intervalCorrection = 0;

    if (compare || test) {
        // DEC 2-41--2-52 and C4/C5. Conditions and modification
        // modes do not change the execution interval. CAM and SKIP
        // read E; only SKIP does not need the previous AC value.
        // Direct/swapped bit tests fetch a mask; right/left use E.
        const skip = op >= 0o330 && op <= 0o337;
        paused = store = false;
        operandRead = test ? !!(op & 0o10) :
            skip || (op >= 0o310 && op <= 0o317);
        acRead = !skip;
        execute = test ? 620 : 450;
    } else if (halfword) {
        // DEC 2-3--2-9: preserve forms need the old destination
        // half, either in AC (basic/I) or E (M/S). Z/O/E forms
        // overwrite that half. Self forms always read/pause E.
        const preserve = !(op & 0o30);
        paused = mode === 3 || (mode === 2 && preserve);
        acRead = mode === 2 || (preserve && mode < 2);
        if (preserve && (op & 4) && mode < 2) execute = 620;
    } else if (boolean) {
        // DEC 2-17--2-23: distinguish the zero-, one- and two-
        // operand truth functions, independently of destination mode.
        const group = op - mode;
        const constant = group === 0o400 || group === 0o474;
        const acOnly = group === 0o424 || group === 0o450;
        const eOnly = group === 0o414 || group === 0o460;
        operandRead = !constant && !acOnly && mode === 0;
        acRead = !constant && !eOnly;
        paused = !constant && !acOnly && mode >= 2;
        store = mode >= 2;
        if ([0o410,0o440,0o454,0o470].includes(group)) {
            execute = 620;
            // C5 gives 620 ns for the execution class, but the
            // chapter 2 M/B totals are 270 ns longer than the
            // resulting stage sum. Preserve that documented
            // interval residual without attributing it to a
            // particular internal pulse or memory phase.
            if (paused) intervalCorrection = 270;
        }
    }

    const state = {time: address.time, coreReady: address.coreReady};
    if (paused) {
        readPause(state, ea);
    } else if (operandRead) {
        state.time += 170;
        memoryAccess(state, ea, false);
        state.time += 160;
    } else {
        state.time += 30;
    }
    if (acRead) state.time += 140;
    state.time += 30;
    state.time += execute;
    if (paused) {
        writeRestart(state, ea);
    } else if (store) {
        state.time += 170;
        memoryAccess(state, ea, true);
        state.time += 130;
    }
    state.time += 30;

    // The historical whole-instruction interval charges residual bank
    // occupation before the next core fetch, not the entire write cycle
    // after write access. For MOVEM this adds 470 ns (2470 ns total).
    return Math.max(state.time, state.coreReady - fetchSetup) + intervalCorrection;
}

function cost(op, ac, ea, operand, coreRead, coreWrite, address = directAddress) {
    const staged = scalarStageCost(op, ea, address);
    if (staged !== null) return staged;
    const value = legacyCost(op, ac, ea, operand, coreRead, coreWrite);
    return value === null ? null : value + address.time - directAddress.time;
}

function attach(cpu, PDP10, sourceFiles) {
    const hash = crypto.createHash("sha256");
    for (const file of [__filename, require.resolve("./p10perf-ka10-float.cjs"), ...sourceFiles])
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
        if (this.regBLT >= 0) {
            steps = 1;
            return get.call(this);
        }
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
        // PCjs uses its internal byte pointer to enter phase 2. This
        // continuation is not a second architectural instruction;
        // chapter 2 byte times already cover the direct pointer path.
        if (!byte)
            addressStep(address, target, indexed,
                        !!(this.regRA & PDP10.OPCODE.I_FIELD));
        return result;
    };
    const read = cpu.readWord;
    cpu.readWord = function(address, modify, indirect) {
        const value = read.call(this, address, modify, indirect);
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
    cpu.writeWord = function(address, value, modify) {
        if (reading) {
            if (!writes) {
                firstWriteAddr = address;
                firstWrite = value;
            }
            lastWriteAddr = address;
            ++writes;
            if (address >= 16) coreWrite = true;
        }
        return write.call(this, address, value, modify);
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
        const bltPointer = this.regBLT;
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
                    steps, addressNs: address.time - directAddress.time,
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
            const pair = bltPointer >= 0 ? bltPointer : firstRead;
            const src = pair === null ? -1 : Math.floor(pair / half);
            const dst = pair === null ? -1 : pair % half;
            const done = dst >= ea;
            // An indexed (but not indirect) BLT has the ordinary startup
            // plus one outer EA index surcharge. The final EA is observed
            // on every repeated PCjs step, so changing EA invalidates the
            // architectural grouping instead of silently pricing it.
            const direct = Math.floor(originalWord / (2 ** 22)) % 2 === 0;
            if (!blt) {
                blt = {fetch, word: originalWord, end: ea,
                    sum: 970 + address.time - directAddress.time,
                    steps: 0, n: 0, next: pair,
                    supported: direct && !user && fetch >= 16 && dst <= ea};
            }
            const next = ((src + 1) % half) * half + (dst + 1) % half;
            if (blt.next !== pair || reads !== (bltPointer >= 0 ? 1 : 2) ||
                (bltPointer >= 0 ? firstReadAddr : secondReadAddr) !== src ||
                firstWriteAddr !== dst || writes !== 1 ||
                (done ? this.regBLT >= 0 : this.regBLT !== next || this.regPC !== fetch))
                invalid = true;
            if (src < 0 || dst < 0 || (src < 16 && dst < 16) ||
                src === ac || dst === ac || dst === fetch || user)
                blt.supported = false;
            blt.sum += src < 16 ? 2260 : 2610;
            blt.steps += steps;
            ++blt.n;
            blt.next = next;
            if (done) {
                bltExtra += blt.n - 1;
                record(op, blt.supported ? blt.sum : null, blt.steps - 1);
                blt = null;
            }
            return;
        }

        let value = null;
        let addressExtra = address.time - directAddress.time;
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
            } else {
                value = cost(op, ac, ea, operand, coreRead, coreWrite, address);
                addressExtra = 0;
            }
            if (value !== null) value += addressExtra;
        }
        record(op, value, steps - 1);
        if (op === 0o256 || op < 0o100) invalid = true;
    };
    const nxm = cpu.nonexistentMemory;
    if (nxm) cpu.nonexistentMemory = function() {
        invalid = true;
        return nxm.call(this);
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
