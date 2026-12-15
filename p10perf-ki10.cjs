"use strict";

// DEC AA-H391A-TK (1982), D-5--D-9. Nominal execution times
// (excluding instruction fetch), ME10/MF10 1 us core, no conflicts.
// Retain nominal intervals; narrow only with documented timing stages.
const fs = require("node:fs");
const crypto = require("node:crypto");
const half = 2 ** 18;
const word = 2 ** 36;

// D-5: even the latest ordinary fetch overlaps by at least 87 ns.
// D-9 places the common 87 ns completion stage after result storage.
const fetchTime = 890;
const finalStage = 87;
const maxResidual = fetchTime - finalStage;

// Ordinary final core-result storage excludes a simultaneous fetch
// data-bus access (D-5). At most the 175 ns fetch setup and the
// post-acknowledgement D-9 completion path can overlap. Use the
// longer D-9 tail, rather than assuming the D-5 typical 147 ns
// overlap after write access or that all fetch setup completed.
// The 280 ns branch also stores a second accumulator.
function coreStoreGap(second) {
    const tail = 60 + (second ? 280 : 170) + finalStage;
    return [fetchTime - 175 - tail, maxResidual];
}

// D-7 published endpoints and D-8/D-9 shift-loop increments. The
// right shift loop moves two places per step (round odd counts up).
// The rounded table and explicit nonzero setup/second-AC-store
// flowchart do not agree exactly. Enclose both nominal derivations
// rather than select a midpoint or claim measured hardware bounds.
// Retain the prior canonical-count domain; large counts have other
// setup paths and are not extrapolated from this ordinary path.
function shiftRange(op, ea) {
    const n = ea >= half / 2 ? ea - half : ea;
    const combined = op >= 0o244;
    const limit = combined ? 71 : 35;
    if (Math.abs(n) > limit) return null;
    if (!n) return [1140,1140];
    const left = n > 0;
    const steps = left ? n : Math.ceil(-n/2);
    const maxSteps = left ? limit : Math.ceil(limit/2);
    const tableLo = (left ? 1140 : 1190) + 110*(steps-1);
    const tableHi = (left ? (combined ? 9060 : 5100) :
                            (combined ? 5150 : 3170)) - 110*(maxSteps-steps);
    const chart = 1140 + (left ? 110 : 220) + 110*steps +
                  (combined ? 220 : 0);
    return [Math.min(tableLo,chart), Math.max(tableHi,chart)];
}

const BIT_TEST_NS = {
    0: [340,510,450,510,450,620,560,620,450,620,560,620,560,620,560,620],
    1: [450,620,560,620,560,730,670,730,560,730,670,730,670,730,670,730],
    8: [1150,1320,1260,1320,1260,1430,1370,1430,1260,1430,1370,1430,1320,1430,1370,1430],
    9: [1260,1430,1370,1430,1370,1540,1480,1540,1370,1540,1480,1540,1480,1540,1480,1540]
};


// Return [minimum, maximum] in ns, and memory operand semantics.
// A read from fast memory replaces 610 ns by 235 ns (D-9).
// D-5 gives separate corrections for storage in fast memory.
function cost(op, ac, ea, acc, operand, indexed) {
    let lo, hi, read = false, write = false, second = false;
    let stackRead = false, specialIndex = false, fetch = 0;
    const mode = op % 4;
    if (op >= 0o200 && op <= 0o217) {
        lo = (op < 0o210 ? [1260,450,1060,1610] :
            [1320,510,1120,1670])[mode];
        read = mode === 0 || mode === 3;
        write = mode >= 2;
        if (!write) fetch = read ? 1 : op >= 0o210 ? 3 : 2;
    } else if (op >= 0o270 && op <= 0o277) {
        lo = [1320,510,1670,1670][mode];
        read = mode !== 1;
        write = mode >= 2;
        if (!write) fetch = read ? 1 : 3;
    } else if (op >= 0o220 && op <= 0o227) {
        lo = (op < 0o224 ? [3470,2660,3820,3820] :
            [3630,2820,3760,3870])[mode];
        hi = (op < 0o224 ? [6380,5570,6730,6730] :
            [7140,6330,7270,7380])[mode];
        read = mode !== 1;
        write = mode >= 2;
        second = op >= 0o224 && mode === 3;
        // D-8 groups 1 and 2 trigger fetch early for register results.
        if (!write) fetch = read ? 1 : 3;
    } else if (op >= 0o230 && op <= 0o237) {
        read = mode !== 1;
        if (operand === null) return null;
        if (!operand) {
            lo = mode === 1 ? 900 : 1710;
            hi = lo + 180;
        } else {
            // Nonzero IDIV except the signed-overflow edge; DIV
            // overflow depends on the full double-length dividend.
            if (op >= 0o234 || (acc === word / 2 && operand === word - 1))
                return null;
            lo = [8160,7350,8290,8400][mode];
            hi = lo + 290;
            write = mode >= 2;
            second = mode === 3;
            if (!write) fetch = read ? 1 : 3;
        }
    } else if ([0o240,0o241,0o242,0o244,0o245,0o246].includes(op)) {
        const range = shiftRange(op, ea);
        if (!range) return null;
        [lo, hi] = range;
        // D-8 shift/rotate group 2: unstarred early fetch trigger.
        fetch = 2;
    } else if (op >= 0o500 && op <= 0o577) {
        const preserve = !(op & 0o30);
        lo = [1260,450,preserve ? 1720 : 1060,1610][mode];
        read = mode === 0 || mode === 3 || (mode === 2 && preserve);
        write = mode >= 2;
        if (!write) fetch = read ? 1 : 2;
    } else if (op >= 0o400 && op <= 0o477) {
        const group = op - mode;
        const noOperand = [0o400,0o424,0o450,0o474].includes(group);
        const orGroup = [0o434,0o454,0o464,0o470].includes(group);
        lo = noOperand ? [450,450,950,950][mode] :
            orGroup ? [1370,560,1720,1720][mode] :
            [1260,450,1610,1610][mode];
        read = !noOperand && mode !== 1;
        write = mode >= 2;
        if (!write) fetch = read ? 1 : 2;
    } else if (op >= 0o600 && op <= 0o677) {
        // D-6 logical test table, order N,NE,NA,NN,Z,...,O.
        const column = op & 0o11;
        const i = ((op & 0o60) >> 2) + ((op & 6) >> 1);
        lo = BIT_TEST_NS[column][i];
        read = !!(op & 8);
        if (!(op & 6)) fetch = read ? 1 : 2;
    } else if (op >= 0o300 && op <= 0o377) {
        const group = (op - 0o300) >> 3;
        lo = [620,1430,560,1370,620,1780,620,1780][group];
        read = !!(group & 1);
        write = group === 5 || group === 7;
    } else if (op === 0o243) {
        // D-9: 560 ns + 110 ns per leading zero modulo 18;
        // D-6 rounded execution range 790..2660 ns.
        let n = 0, w = acc;
        if (w) {
            while (w < word / 2) {
                w *= 2;
                ++n;
            }
        }
        lo = 790 + 110 * (n % 18);
    } else if (op === 0o250) {
        lo = 1610; read = write = true;
    } else if (op === 0o252 || op === 0o253) {
        lo = 570;
    } else if ((op === 0o254 && ac === 0) || op === 0o255) {
        lo = 340;
    } else if (op >= 0o260 && op <= 0o263) {
        const stack = acc % half;
        if ((op <= 0o261 ? (stack + 1) % half : stack) < 16)
            return null;
        lo = [1120,1940,2160,1430][op - 0o260];
        read = op === 0o261;
        stackRead = op >= 0o262;
        write = op === 0o262; // E is destination; stack itself is core.
        specialIndex = op >= 0o262;
    } else if (op === 0o264 || op === 0o265 || op === 0o266) {
        lo = [950,450,1060][op - 0o264];
        write = op !== 0o265;
    } else {
        return null;
    }
    if (hi === undefined) hi = lo;
    let correction = indexed ? 60 : 0;
    if (indexed) {
        if (specialIndex) correction += 120;
        else if (!read && !stackRead) correction += 110;
    }
    if (ea < 16) {
        if (read) correction -= 375;
        if (write) correction += second ? 30 : -80;
    }
    lo += correction;
    hi += correction;
    // D-8 gives fetch trigger positions for these selected read-only
    // and immediate paths. Other paths retain the full possible
    // unoverlapped fetch allowance instead of inventing a trigger.
    // 138 ns direct EA stage, 175+43 ns group 1 trigger,
    // group 2 starts 110 ns later (170 for starred indexed operations).
    let gapLo = 0, gapHi = maxResidual;
    if (fetch && !write) {
        const start = 138 + (indexed ? 60 : 0) +
            (fetch === 1 ? 218 : fetch === 3 && indexed ? 170 : 110);
        gapLo = Math.max(0, Math.min(maxResidual, fetchTime - (hi - start)));
        gapHi = Math.max(0, Math.min(maxResidual, fetchTime - (lo - start)));
    } else if (write && ea >= 16) {
        [gapLo, gapHi] = coreStoreGap(second);
    } else if ((op >= 0o300 && op <= 0o377 && !write) ||
               op === 0o252 || op === 0o253 || op === 0o265 ||
               op === 0o260 || op === 0o263) {
        // D-9 fetch at end: arithmetic test/control, JSP, PUSHJ,
        // POPJ. Here no additional memory result follows that trigger.
        // PUSHJ has already performed its stack write in execution.
        gapLo = gapHi = maxResidual;
    } else if (op >= 0o600 && op <= 0o677 && (op & 6)) {
        // D-9: logical tests except never skip trigger 110 ns before
        // the end of execution, then the common 87 ns completion.
        gapLo = gapHi = maxResidual - 110;
    }
    return [lo, hi, gapLo, gapHi];
}

// D-6/D-7 direct unindexed nominal execution ranges. Only admit
// special paths whose observed memory accesses fit the table's conditions.
const floatingRanges = [
    [2450,6200], [2790,6540], [2800,6550], [2800,6550],
    [2450,6260], [1750,5560], [2800,6610], [2800,6610],
    [2620,6370], [2960,6710], [2970,6730], [2970,6730],
    [2620,6430], [1980,5790], [2980,6790], [2980,6790],
    [3650,4830], [3990,5170], [4000,5180], [4000,5180],
    [3650,4890], [2950,3590], [4000,5240], [4000,5240],
    [7120,7750], [7770,8520], [7470,8100], [7470,8100],
    [7490,7950], [6790,7250], [7840,8300], [7840,8300]
];

// Positive normalized single-precision fractions. Exclude exceptional
// exponent and division paths unless their own table entry is selected.
function normalized(w) {
    return Number.isSafeInteger(w) && w > 0 && w < word / 2 &&
        w % (2 ** 27) >= 2 ** 26;
}

// For D-format operands the low sign bit is redundant. Convert the
// signed fraction to magnitude before testing normalization/exponent.
function floatForm(high, low = 0, allowUnnormalized = false) {
    if (!Number.isSafeInteger(high) || high < 0 || high >= word ||
        !Number.isSafeInteger(low) || low < 0 || low >= word) return null;
    low %= word/2;
    if (!high && !low) return {zero: true, exp: 0};
    const magnitude = high >= word/2 ? word-high-(low ? 1 : 0) : high;
    if (!normalized(magnitude)) {
        // DEC p. 2-23--24: DFAD/DFSB normalize even if the original
        // operand was unnormalized. A nonzero low fraction with a
        // zero high fraction is used by integer-to-double expansion.
        // Do not admit malformed exponent-only representations of zero.
        if (!allowUnnormalized || magnitude >= word/2 ||
            (!(magnitude % 2**27) && !low)) return null;
    }
    return {zero: false, exp: Math.floor(magnitude/2**27)};
}

// D-7 gives ranges for ordinary signed floating arithmetic, not just
// positive operands. Preserve the published ranges (including zero
// operands/cancellation); the no-divide rows are separate. Restrict
// exponent extremes and unsupported exceptional execution. D-5 and
// D-9 supply final-index and single-operand fast-memory corrections.
function floatCost(op, ac, ea, acc, acc2, index, addresses,
                   reads, firstAddr, first, secondAddr, second, cpu) {
    if (addresses !== 1 || (cpu.flags & 0o40140)) return null;
    const double = op >= 0o110 && op <= 0o113;
    const immediate = !double && (op & 7) === 5;
    const store = !double && (op & 3) >= 2;
    const memoryOnly = !double && (op & 3) === 2;
    const group = double ? op-0o110 : (op >> 3) & 3;
    if (op === 0o171) return null;
    if (immediate ? reads !== 0 :
        reads !== (double ? 2 : 1) || firstAddr !== ea ||
        (double && (ea >= half-1 || secondAddr !== ea+1))) return null;
    const normalizeInput = double && group < 2;
    const a = floatForm(acc, double ? acc2 : 0, normalizeInput);
    const b = floatForm(immediate ? ea*half : first, double ? second : 0,
                        normalizeInput);
    const r = memoryOnly ? a : floatForm(cpu.accumulator[ac],
        double ? cpu.accumulator[(ac+1)%16] : 0);
    if (!a || !b || !r || (group === 3 && b.zero)) return null;
    const floor = double && group >= 2 ? 80 : 64;
    if ([a,b].some(x => !x.zero && (x.exp < floor || x.exp > 223))) return null;
    if (!a.zero && !b.zero) {
        if (group < 2 && Math.abs(a.exp-b.exp) > 63) return null;
        if (group === 2 && (a.exp+b.exp < 161 || a.exp+b.exp > 350)) return null;
        if (group === 3 && Math.abs(a.exp-b.exp) > 95) return null;
    }
    const [lo,hi] = double ? [[2590,7000],[2590,7190],
        [6890,10590],[14880,15240]][group] : floatingRanges[op-0o140];
    const correction = (index ? (immediate ? 170 : 60) : 0) -
        (!double && !immediate && ea < 16 ? 375 : 0) -
        (store && ea < 16 ? 80 : 0);
    // As with double moves, the precise double-read overlap is not
    // established. Retain the full possible nominal fast-read saving.
    const saving = double ? 375*(Number(ea<16)+Number(ea+1<16)) : 0;
    return [lo+correction-saving,hi+correction,0,maxResidual];
}

// D-7 includes the signed DIV execution interval. Admit ordinary
// successful register-result forms only when the observed quotient
// and remainder agree with exact 71-bit arithmetic. Bit 0 of the
// low dividend word is redundant and does not contribute magnitude.
// BigInt is host-only and used solely for this eligibility check.
function registerDivideCost(op, ac, ea, acc, acc2, operand, index,
                            addresses, reads, firstAddr, first, cpu) {
    const mode = op & 3;
    if (mode > 1 || !operand || addresses !== 1) return null;
    if (mode === 0 ? reads !== 1 || firstAddr !== ea || first !== operand :
                     reads !== 0 || operand !== ea) return null;
    const signed = w => BigInt(w >= word/2 ? w-word : w);
    const dividend = signed(acc) * BigInt(word/2) + BigInt(acc2 % (word/2));
    const divisor = signed(operand);
    const quotient = dividend / divisor;
    const remainder = dividend % divisor;
    // Keep the exceptional signed-limit quotient outside this model.
    if (quotient <= -BigInt(word/2) || quotient >= BigInt(word/2) ||
        Number(BigInt.asUintN(36, quotient)) !== cpu.accumulator[ac] ||
        Number(BigInt.asUintN(36, remainder)) !== cpu.accumulator[(ac+1)%16])
        return null;
    const correction = (index ? (mode === 1 ? 170 : 60) : 0) -
                       (mode === 0 && ea < 16 ? 375 : 0);
    const base = (mode === 1 ? 7290 : 8100) + correction;
    // Successful register-result DIV is much longer than the early
    // D-8 group 1/2 fetch, even at its minimum execution time.
    return [base,base+410,0,0];
}

// D-5--D-9: ordinary local byte pointers. Apply the documented
// indexing and fast-memory corrections separately to each operand
// phase. Keep the published byte execution ranges: no fitted costs.
function byteCost(op, ea, index, addresses, reads, firstAddr, first,
                  secondAddr, innerWord, innerAddress, innerIndexValue,
                  initialFPD, cpu) {
    if (initialFPD || firstAddr !== ea || !Number.isSafeInteger(first) ||
        first < 0 || first >= word) return null;
    const p = Math.floor(first / 2 ** 30);
    const size = Math.floor(first / 2 ** 24) % 64;
    const inc = op === 0o133 || op === 0o134 || op === 0o136;
    const wrap = inc && p < size;
    const pos = inc ? (wrap ? 36-size : p-size) : p;
    const target = first % half + (wrap ? 1 : 0);
    if (size < 1 || size > 36 || p > 36 || pos < 0 ||
        pos + size > 36 || target >= half) return null;
    const pointer = pos * 2 ** 30 + first % (2 ** 30) + (wrap ? 1 : 0);
    let correction = (index ? 60 : 0) - (ea < 16 ? 375 : 0);
    if (inc && ea < 16) correction -= 80;
    if (op === 0o133) {
        // IBP changes P/Y only; it does not interpret the I/X fields.
        if (addresses !== 1 || reads !== 1 ||
            (ea < 16 && cpu.accumulator[ea] !== pointer)) return null;
        const gap = ea < 16 ? [0,maxResidual] : coreStoreGap(false);
        return [1900+correction,1900+correction,...gap];
    }
    // The second observed EA calculation must start with the actual
    // (possibly incremented) pointer. Reject indirect/reserved bits,
    // missing or inconsistent witnesses and pointer/data aliasing.
    if (addresses !== 2 || reads !== 2 || innerWord !== pointer)
        return null;
    const ix = Math.floor(pointer / half) % 64;
    if (ix >= 16) return null;
    if (ix && (!Number.isSafeInteger(innerIndexValue) ||
               innerIndexValue < 0 || innerIndexValue >= word)) return null;
    const resolved = (target + (ix ? innerIndexValue % half : 0)) % half;
    if (resolved !== innerAddress || resolved !== secondAddr ||
        resolved === ea) return null;
    if (ix) correction += 60;
    if (resolved < 16) {
        correction -= 375;
        if (op === 0o136 || op === 0o137) correction -= 80;
    }
    const [lo, hi] = [[3540,7390],[2870,6720],
                      [3800,5670],[3120,4990]][op-0o134];
    // D-8 group 1 starts the next fetch 43 ns after the second
    // operand read request setup. Even the fast data read leaves
    // 235-43+28+610+87 = 917 ns before a load completes (D-9).
    // ILDB's pointer write precedes this trigger. There is no final
    // core write for either load; the full 890 ns fetch can overlap.
    const gap = op === 0o134 || op === 0o135 ? [0,0] :
        resolved >= 16 ? coreStoreGap(false) : [0,maxResidual];
    return [lo+correction,hi+correction,...gap];
}

// D-7 double move table, D-5 final EA and fast storage corrections,
// D-8/D-9 memory read access times. The double-read fetch overlap is
// not specified in the available flowchart; retain the nominal
// envelope of zero through the full per-read saving for fast E/E+1.
// Double stores repeat the D-9 storage stage via C4. Apply the 80 ns
// fast-memory correction per storage, not the second-AC correction.
function doubleMoveCost(op, ac, ea, acc, acc2, index, addresses,
                        reads, firstAddr, first, secondAddr, second,
                        initialFPD, cpu) {
    if (addresses !== 1 || ea >= half-1 || initialFPD ||
        (cpu.flags & 0o20000)) return null;
    const store = op >= 0o124;
    const negate = !!(op & 1);
    // The manual explicitly excludes an upward-overlapping store.
    if (store && ea === ac+1) return null;
    if (store ? reads !== 0 :
        reads !== 2 || firstAddr !== ea || secondAddr !== ea+1)
        return null;
    const high = store ? acc : first;
    const low = store ? acc2 : second;
    // KI10 negation ignores the low sign and does not set carry flags
    // (appendix A processor differences). The resulting low sign is 0.
    let a = high, b = low;
    if (negate) {
        const n = -((BigInt(high) << 35n) + BigInt(low % (word/2)));
        const bits = BigInt.asUintN(71, n);
        a = Number(bits >> 35n);
        b = Number(bits & ((1n << 35n)-1n));
    }
    // Verify destination registers, without additional guest reads.
    if (!store && (cpu.accumulator[ac] !== a ||
                   cpu.accumulator[(ac+1)%16] !== b)) return null;
    // Core stores are checked by the guest semantic oracle; fast
    // destinations can also be checked from the existing AC state.
    if (store && ((ea < 16 && cpu.accumulator[ea] !== a) ||
                  (ea+1 < 16 && cpu.accumulator[ea+1] !== b))) return null;
    const fast = Number(ea < 16) + Number(ea+1 < 16);
    const base = store ? (negate ? 2310 : 1850) :
                         (negate ? 2070 : 1730);
    const upper = base + (!store && negate ? 60 : 0) +
                  (index ? (store ? 170 : 60) : 0) -
                  (store ? 80*fast : 0);
    const lower = upper - (!store && negate ? 60 : 0) -
                  (store ? 0 : 375*fast);
    return [lower,upper,0,maxResidual];
}

function specialCost(op, ac, ea, acc, acc2, index, addresses,
                     reads, firstAddr, first, secondAddr, second, result) {
    const range = (lo, hi = lo) => [lo, hi, 0, maxResidual];
    // No special EA/overlap corrections invented for multi-stage paths.
    if (addresses < 1) return null;
    // JRA is an explicit exception to the usual final-index rule.
    if (op === 0o267 && addresses === 1 && reads === 1 &&
        firstAddr === Math.floor(acc/half) && firstAddr >= 16 &&
        result === first) {
        const ns = 1590 + (index ? 180 : 0);
        // D-9: JRA triggers fetch 110 ns before the end, followed
        // by the 87 ns completion stage (no final memory result).
        return [ns,ns,maxResidual-110,maxResidual-110];
    }
    if (op === 0o251) {
        const src = Math.floor(acc / half), dst = acc % half;
        const n = ea - dst + 1;
        if (addresses !== 1 || n < 1 || src+n > half ||
            reads !== n || firstAddr !== src ||
            (src <= ac && ac < src+n) ||
            (dst <= ac && ac < dst+n)) return null;
        // Core/core, AC/core and core/AC. No AC/AC or crossing
        // memory class during an individual transfer sequence.
        if ((src < 16 && src+n > 16) || (dst < 16 && dst+n > 16) ||
            (src < 16 && dst < 16)) return null;
        // D-5: the final index is charged once; BLT fetches an operand.
        return range(1350 + (index ? 60 : 0) +
                     n * (src < 16 ? 1210 : dst < 16 ? 1420 : 1590));
    }
    if (index) return null;
    if (addresses !== 1) return null;
    // D-5 states DFN/UFA use E=A+1, unlike other table rows.
    if (ea === ac+1 && reads === 1 && firstAddr === ea) {
        if (op === 0o131 && normalized(acc))
            return range(1500);
        if (op === 0o130 && normalized(acc) && normalized(first) &&
            Math.abs(Math.floor(acc/2**27)-Math.floor(first/2**27)) <= 27 &&
            Math.max(acc,first) < 223*2**27)
            return range(1910,3860);
    }
    if (op === 0o122 || op === 0o126 || op === 0o127) {
        if (ea < 16 || reads !== 1 || firstAddr !== ea) return null;
        if (op === 0o127) return first > 0 && first < word/2 &&
            normalized(result) ? range(2100,6070) : null;
        // Only positive normalized values representable as integers.
        if (!normalized(first) || Math.floor(first / 2 ** 27) > 163) return null;
        return range(1720,3310);
    }
    if (op === 0o132 && normalized(acc) && normalized(result)) {
        const n = ea >= half/2 ? ea-half : ea;
        if (n >= -256 && n <= 255 &&
            result === acc+n*2**27)
            return range(1020,1190);
    }
    return null;
}

function create(sourceFiles) {
    const hash = crypto.createHash("sha256");
    for (const file of [__filename, ...sourceFiles])
        hash.update(fs.readFileSync(file));
    const model = hash.digest("hex");
    const counts = new Float64Array(512);
    const priced = new Float64Array(512);
    const lower = new Float64Array(512);
    const upper = new Float64Array(512);
    let total = 0, known = 0, min = 0, max = 0;
    let fetchMin = 0, fetchMax = 0, gapMin = 890, gapMax = 890;
    let invalid = false, terminal = false, seen = 0, op = 0, ac = 0;
    let acc = 0, ea = -1, operand = null, addressWord = 0, addressNs = 0;
    let supported = false, index = false;
    let acc2 = 0, addresses = 0, innerIndex = false, reads = 0;
    let firstAddr = -1, first = null, secondAddr = -1, second = null;
    let currentCPU = null, initialFPD = false;
    let innerWord = null, innerAddress = -1, innerIndexValue = null;
    const indexed = w => !!(w & 0o17000000);
    const observer = {
        cycleStart(cpu) {
            currentCPU = cpu;
            seen = 0;
            supported = !cpu.pageEnable && !cpu.userMode &&
                !cpu.interruptMode && !cpu.PXCTflags && cpu.PC >= 16;
            ea = -1;
            operand = null;
            addressNs = 0;
            addresses = reads = 0;
            firstAddr = secondAddr = -1;
            first = second = null;
            innerIndex = false;
            innerWord = innerIndexValue = null;
            innerAddress = -1;
            if (cpu.pageEnable || cpu.userMode || cpu.interruptMode ||
                cpu.PXCTflags) invalid = true;
        },
        instruction(cpu, w, trap) {
            if (++seen !== 1 || trap || cpu.interruptMode) invalid = true;
            op = Math.floor(w / 2 ** 27);
            ac = Math.floor(w / 2 ** 23) % 16;
            acc = cpu.accumulator[ac];
            acc2 = cpu.accumulator[(ac+1)%16];
            initialFPD = !!(cpu.flags & 0o20000);
            if (op < 0o100 || op === 0o256 || op >= 0o700) invalid = true;
        },
        addressStart(w) {
            ++addresses;
            if (addresses > 1 && (w & 0o37000000)) innerIndex = true;
            if (addresses === 2) {
                innerWord = w;
                const ix = Math.floor(w / half) % 16;
                // Observe the register already used by the EA decoder,
                // including a pointer increment in an AC in phase one.
                innerIndexValue = ix ? currentCPU.accumulator[ix] : null;
            }
            addressWord = w;
        },
        indirect(address, w) {
            // D-5: 1.02 us per unindexed indirect cycle, 1.08 indexed.
            // D-8/D-9: fast address-word fetch reduces read access by 375 ns.
            addressNs += 1020 + (indexed(addressWord) ? 60 : 0) -
                (address < 16 ? 375 : 0);
            addressWord = w;
            if (w < 0) supported = false;
        },
        addressEnd(address) {
            if (addresses === 1) {
                ea = address < 0 ? -1 : address % half;
                index = indexed(addressWord);
            } else if (address < 0) supported = false;
            else if (addresses === 2) innerAddress = address % half;
        },
        operand(w) { operand = w < 0 ? null : w; },
        read(address, value) {
            // The instruction fetch precedes the XCT observer callback.
            // Operand accounting starts only after decode.
            if (seen !== 1) return;
            if (value < 0) supported = false;
            if (reads === 0) { firstAddr = address; first = value; }
            if (reads === 1) { secondAddr = address; second = value; }
            ++reads;
        },
        cycleEnd(cpu) {
            if (seen !== 1 || cpu.pageEnable || cpu.userMode ||
                cpu.interruptMode || cpu.PXCTflags) invalid = true;
            if (cpu.halt) {
                terminal = seen === 1 && op === 0o254 && ac === 4;
                return;
            }
            if (seen !== 1) return;
            ++total;
            ++counts[op];
            let value = supported && ea >= 0 ?
                cost(op, ac, ea, acc, operand, index) : null;
            if (!value && supported && ea >= 0 && op >= 0o133 && op <= 0o137)
                value = byteCost(op, ea, index, addresses, reads, firstAddr,
                    first, secondAddr, innerWord, innerAddress,
                    innerIndexValue, initialFPD, cpu);
            if (!value && supported && ea >= 0 && (op === 0o234 || op === 0o235))
                value = registerDivideCost(op, ac, ea, acc, acc2, operand,
                    index, addresses, reads, firstAddr, first, cpu);
            if (!value && supported && ea >= 0 && !index &&
                op >= 0o236 && op <= 0o237 && operand > 0 &&
                operand < word/2 && acc < operand && acc2 < word/2 &&
                ((op & 3) === 1 || ea >= 16)) {
                const base = [8100,7290,8230,8340][op & 3];
                value = [base, base+410, ...coreStoreGap((op & 3) === 3)];
            }
            if (!value && supported && ea >= 0 && !innerIndex &&
                [0o120,0o121,0o124,0o125].includes(op))
                value = doubleMoveCost(op, ac, ea, acc, acc2, index,
                    addresses, reads, firstAddr, first, secondAddr,
                    second, initialFPD, cpu);
            if (!value && supported && ea >= 0 && !innerIndex &&
                ((op >= 0o110 && op <= 0o113) || (op >= 0o140 && op <= 0o177)))
                value = floatCost(op, ac, ea, acc, acc2, index, addresses,
                    reads, firstAddr, first, secondAddr, second, cpu);
            if (!value && supported && ea >= 0 && !innerIndex)
                value = specialCost(op, ac, ea, acc, acc2, index,
                    addresses, reads, firstAddr, first, secondAddr, second,
                    cpu.accumulator[ac]);
            if (value) {
                const lo = value[0] + addressNs, hi = value[1] + addressNs;
                ++known;
                ++priced[op];
                lower[op] += lo;
                upper[op] += hi;
                min += lo;
                max += hi;
            }
            // Charge the initial fetch or previous instruction's
            // residual fetch, not the terminal HALT fetch.
            fetchMin += gapMin;
            fetchMax += gapMax;
            gapMin = value ? value[2] : 0;
            gapMax = value ? value[3] : 890;
        }
    };
    function finish(reason, cycles) {
        if (reason !== "HALT" || invalid || !terminal || total + 1 !== cycles ||
            ![total, known, min, max, fetchMin, fetchMax].every(Number.isSafeInteger)) {
            console.error("\nP10PERF_KI_V1 unavailable");
            return;
        }
        console.error("\nP10PERF_KI_V1", model, total, known, min, max, fetchMin, fetchMax);
        for (let op = 0; op < 512; ++op)
            if (counts[op]) console.error("P10PERF_KI_OP_V1",
                op.toString(8).padStart(3, "0"), counts[op], priced[op], lower[op], upper[op]);
        console.error("P10PERF_KI_END_V1");
    }
    return {observer, finish};
}

module.exports = {create, cost};
