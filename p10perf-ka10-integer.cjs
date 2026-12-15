"use strict";

// DEC-10-HGAA-D (May 1968), chapter 2. Nominal nanoseconds for
// unrestricted operation, code and E in the same 1 us core module,
// fast ACs. This is a declared historical configuration, not PCjs
// hardware timing. Unsupported paths are counted but never priced.
const fs = require("node:fs");
const crypto = require("node:crypto");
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
    // 2-25--2-26, 2-31--2-32. Limit initial coverage to canonical,
    // nonzero signed counts of magnitude <=255. No guessed zero timing.
    if ([0o240,0o241,0o242,0o244,0o245,0o246].includes(op)) {
        const n = ea >= half / 2 ? ea - half : ea;
        if (!n || Math.abs(n) > 255) return null;
        return (n > 0 ? 1620 : 1460) + (op >= 0o244 ? 380 : 0) +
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
    if (op === 0o250 && ea >= 16) return 2900;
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
    for (const file of [__filename, ...sourceFiles])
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
    const get = cpu.getOpcode;
    cpu.getOpcode = function() {
        const continuation = !!(this.regRA & PDP10.OPCODE.I_FIELD);
        if (!continuation) {
            steps = 0;
            address.time = 0;
            address.coreReady = 0;
            fetch = this.regXC >= 0 ? this.regXC : this.regPC;
            if (this.regXC >= 0) invalid = true; // XCT is not an outer interval.
        }
        const target = continuation ? this.regEA : fetch;
        ++steps;
        const result = get.call(this);
        const indexed = !!((this.regRA >> PDP10.OPCODE.X_SHIFT) & PDP10.OPCODE.X_MASK);
        addressStep(address, target, indexed,
                    !!(this.regRA & PDP10.OPCODE.I_FIELD));
        return result;
    };
    const read = cpu.readWord;
    cpu.readWord = function(address) {
        const value = read.call(this, address);
        if (reading) {
            if (address === ea) operand = value;
            if (address >= 16) coreRead = true;
        }
        return value;
    };
    const write = cpu.writeWord;
    cpu.writeWord = function(address, value) {
        if (reading && address >= 16) coreWrite = true;
        return write.call(this, address, value);
    };
    const decode = cpu.opDecode;
    let total = 0, known = 0, sum = 0, extra = 0;
    cpu.opDecode = function(encoded) {
        const op = Math.floor(encoded / 16), ac = encoded % 16;
        const user = !!(this.regPS & PDP10.PSFLAG.USERF);
        ea = this.regEA;
        operand = null;
        coreRead = coreWrite = false;
        reading = true;
        try { decode(encoded); } finally { reading = false; }
        if (op === 0o254 && ac === 4 && !user) {
            terminal = true;
            extra += steps - 1;
            return;
        }
        // Code in core, no relocation. For this subset, operand access
        // or memory store follows the last address fetch late enough
        // that no further core wait is required. Do not apply this
        // address differential to unsupported instruction paths.
        let value = !user && fetch >= 16 ? cost(op, ac, ea, operand, coreRead, coreWrite) : null;
        if (value !== null) value += address.time - 1000;
        ++total;
        ++counts[op];
        extra += steps - 1;
        if (value !== null) {
            ++known;
            ++priced[op];
            ns[op] += value;
            sum += value;
        }
        if (op === 0o256 || op < 0o100) invalid = true;
    };
    const irq = cpu.checkInterrupts;
    cpu.checkInterrupts = function() {
        const result = irq.call(this);
        if (result) invalid = true;
        return result;
    };
    return function finish(reason, cycles) {
        if (reason !== "HALT" || invalid || !terminal ||
            total + extra + 1 !== cycles ||
            ![total, known, sum, extra].every(Number.isSafeInteger)) {
            console.error("\nP10PERF_KA_V1 unavailable");
            return;
        }
        console.error("\nP10PERF_KA_V1", model, total, known, sum, extra);
        for (let op = 0; op < 512; ++op)
            if (counts[op]) console.error("P10PERF_KA_OP_V1",
                op.toString(8).padStart(3, "0"), counts[op], priced[op], ns[op]);
        console.error("P10PERF_KA_END_V1");
    };
}

module.exports = {attach, cost, transitions, addressStep};
