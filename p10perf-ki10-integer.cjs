"use strict";

// DEC AA-H391A-TK (1982), D-5--D-9. Nominal execution times
// (excluding instruction fetch), ME10/MF10 1 us core, no conflicts.
// Ranges remain ranges. No operand-dependent estimate is substituted.
const fs = require("node:fs");
const crypto = require("node:crypto");
const half = 2 ** 18;
const word = 2 ** 36;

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
        }
    } else if ([0o240,0o241,0o242,0o244,0o245,0o246].includes(op)) {
        const n = ea >= half / 2 ? ea - half : ea;
        if (!n || Math.abs(n) > (op >= 0o244 ? 71 : 35)) return null;
        lo = n > 0 ? 1140 : 1190;
        hi = n > 0 ? (op >= 0o244 ? 9060 : 5100) :
            (op >= 0o244 ? 5150 : 3170);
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
    // group 2 starts 110 ns later (170 for starred indexed ADDI/SUBI).
    let gapLo = 0, gapHi = 890;
    if (fetch && !write) {
        const start = 138 + (indexed ? 60 : 0) +
            (fetch === 1 ? 218 : fetch === 3 && indexed ? 170 : 110);
        gapLo = Math.max(0, Math.min(890, 890 - (hi - start)));
        gapHi = Math.max(0, Math.min(890, 890 - (lo - start)));
    }
    return [lo, hi, gapLo, gapHi];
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
    const indexed = w => !!(w & 0o17000000);
    const observer = {
        cycleStart(cpu) {
            seen = 0;
            supported = !cpu.pageEnable && !cpu.userMode &&
                !cpu.interruptMode && !cpu.PXCTflags && cpu.PC >= 16;
            ea = -1;
            operand = null;
            addressNs = 0;
            if (cpu.pageEnable || cpu.userMode || cpu.interruptMode ||
                cpu.PXCTflags) invalid = true;
        },
        instruction(cpu, w, trap) {
            if (++seen !== 1 || trap || cpu.interruptMode) invalid = true;
            op = Math.floor(w / 2 ** 27);
            ac = Math.floor(w / 2 ** 23) % 16;
            acc = cpu.accumulator[ac];
            if (op < 0o100 || op === 0o256 || op >= 0o700) invalid = true;
        },
        addressStart(w) { addressWord = w; },
        indirect(address, w) {
            // D-5: 1.02 us per unindexed indirect cycle, 1.08 indexed.
            // D-8/D-9: fast address-word fetch reduces read access by 375 ns.
            addressNs += 1020 + (indexed(addressWord) ? 60 : 0) -
                (address < 16 ? 375 : 0);
            addressWord = w;
            if (w < 0) supported = false;
        },
        addressEnd(address) {
            ea = address < 0 ? -1 : address % half;
            index = indexed(addressWord);
        },
        operand(w) { operand = w < 0 ? null : w; },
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
            const value = supported && ea >= 0 ?
                cost(op, ac, ea, acc, operand, index) : null;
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
