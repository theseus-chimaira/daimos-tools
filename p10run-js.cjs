#!/usr/bin/env node
"use strict";

// Bare-metal batch protocol v1. The input is an already-linked absolute
// DXR2 file and a bounded execution/readback request. No OS, browser or
// asynchronous device activity is started. All numeric words are octal.
const fs = require("node:fs");
const path = require("node:path");
const {pathToFileURL} = require("node:url");
const half = 2 ** 18;
const word = 2 ** 36;

function octal(text, limit) {
    if (!/^[0-7]+$/.test(text)) throw Error("invalid octal field");
    const n = Number.parseInt(text, 8);
    if (!Number.isSafeInteger(n) || n >= limit) throw Error("octal field out of range");
    return n;
}
function fmt(n, width) {
    if (!Number.isSafeInteger(n) || n < 0 || n >= word)
        throw Error("invalid processor word");
    return n.toString(8).padStart(width, "0");
}
function loadAbsolute(context, filename, base, entry) {
    const data = fs.readFileSync(filename);
    if (data.length < 24 || data.length % 8) throw Error("invalid DXR2 length");
    function get(i) {
        const lo = data.readUInt32LE(i * 8);
        const hi = data.readUInt32LE(i * 8 + 4);
        if (hi >= 16) throw Error("invalid DXR2 word");
        return hi * 2 ** 32 + lo;
    }
    const h = get(0), size = get(1), meta = get(2);
    const count = Math.floor(size / half), bss = size % 0o200000;
    if (Math.floor(h / half) !== 0o447062 || (meta % half < 1 || meta % half > 1024) ||
        Math.floor(meta / half) > count || h % half >= count ||
        entry !== base + h % half || base < 16 || base + count + bss > (context.memoryWords || half) ||
        data.length !== (3 + count + Math.ceil(count / 36)) * 8)
        throw Error("invalid absolute DXR2 layout");
    // p10run links at the final address. Never silently relocate a file.
    for (let i = 3 + count; i < data.length / 8; ++i)
        if (get(i) !== 0) throw Error("relocatable image not supported");
    for (let i = 0; i < count; ++i) context.writeWordByPhysical(base + i, get(3 + i));
}

// These adapters expose memory and bounded execution, not a second CPU.
function ki10(root) {
    const {createMachine} = require(path.join(root, "node.js"));
    const profile = process.env.P10PERF_KI_V1 === "1" ?
        require("./p10perf-ki10.cjs").create([__filename,
            ...["node.js", "pdp10.js", "fpp10.js", "io.js", "boot.js"].map(
                name => path.join(root, name))]) : null;
    const machine = createMachine({console: {log: () => {}},
        instructionObserver: profile ? profile.observer : null});
    const c = machine.context;
    // The interactive core preloads BOOTS. A bare-metal run starts with
    // fresh, zeroed core and reset registers, just like the SIMH test.
    c.CPU.memory.fill(0);
    c.resetCPU();
    return {
        writeWordByPhysical: c.writeWordByPhysical,
        read(a) { return a < 16 ? c.CPU.accumulator[a] : c.readWordByPhysical(a); },
        start(entry) { c.CPU.PC = entry; c.CPU.halt = 0; },
        pc() { return c.CPU.PC; },
        atLowCore() { return c.CPU.PC === 0o20; },
        step() { c.executeCycle(); return c.CPU.halt ? "HALT" : null; },
        finishProfile: profile ? profile.finish : null,
        close() { machine.close(); }
    };
}

async function ka10(root) {
    const modules = path.join(root, "machines/dec/pdp10/modules/v2");
    const load = name => import(pathToFileURL(path.join(modules, name + ".js")).href);
    const {default: CPUState} = await load("cpustate");
    const {default: Bus} = await load("bus");
    const {default: Memory} = await load("memory");
    const {default: SerialPort} = await load("serial");
    const {PDP10} = await load("defines");
    await load("cpuops");
    const cpu = new CPUState({id: "batch.cpu", model: PDP10.MODEL_KA10});
    const bus = new Bus({id: "batch.bus", busWidth: 18}, cpu, null);
    // Keep diagnostic chatter out of the machine-readable output.
    cpu.printf = bus.printf = () => {};
    cpu.initBus({panel: null}, bus, cpu, null);
    // Configure real populated core in whole PCjs memory blocks.
    const memoryText = process.env.P10RUN_PCJS_MEMORY_WORDS || String(half);
    const memoryWords = Number(memoryText);
    if (!/^[0-9]+$/.test(memoryText) || !Number.isSafeInteger(memoryWords) ||
        memoryWords < bus.nBlockSize || memoryWords > half || memoryWords % bus.nBlockSize)
        throw Error("invalid KA10 memory capacity (whole 16K-word banks required)");
    if (!bus.addMemory(0, memoryWords, Memory.TYPE.RAM)) throw Error("KA10 RAM setup failed");
    cpu.reset();
    const cty = new SerialPort({id: "batch.cty", adapter: 0});
    cty.printf = () => {};
    cty.sendData = b => { process.stderr.write(Buffer.from([b & 0x7f])); return true; };
    cty.initBus({panel: null}, bus, cpu, null);
    cty.reset();
    const finishProfile = process.env.P10PERF_KA_V1 === "1" ?
        require("./p10perf-ka10.cjs").attach(cpu, PDP10,
            [__filename, ...["cpustate", "cpuops", "defines"].map(
                name => path.join(modules, name + ".js"))]) : null;
    let reason = null;
    const stop = cpu.stopCPU.bind(cpu);
    const undefinedOp = cpu.opUndefined.bind(cpu);
    cpu.stopCPU = function(...args) {
        if (!reason) {
            const op = Math.floor(cpu.regOP / 2 ** 23);
            reason = op === 0o254 * 16 + 4 ? "HALT" : "ERROR";
        }
        return stop(...args);
    };
    cpu.opUndefined = function(...args) {
        reason = "UNIMPLEMENTED";
        return undefinedOp(...args);
    };
    return {
        memoryWords,
        writeWordByPhysical(a, w) { bus.setWordDirect(a, w); },
        read(a) {
            if (a >= memoryWords) throw Error("readback outside populated KA10 core");
            return bus.getWordDirect(a);
        },
        start(entry) { cpu.setPC(entry); },
        pc() { return cpu.getPC(); },
        atLowCore() {
            return cpu.regXC < 0 && !(cpu.regRA & PDP10.OPCODE.I_FIELD) &&
                cpu.getPC() === 0o20;
        },
        // PCjs counts an indirect address resolution as a separate
        // cycle. A budget bounds these cycles as well as instructions.
        step() { cpu.stepCPU(0); cpu.updateTimers(1); return reason; },
        finishProfile,
        close() {}
    };
}

async function runBatch(backend, request) {
    const lines = fs.readFileSync(request, "utf8").trimEnd().split("\n");
    if (lines.shift() !== "P10RUN_BATCH_V1") throw Error("invalid batch protocol");
    const image = lines.shift();
    const base = octal(lines.shift(), half), entry = octal(lines.shift(), half);
    const limit = lines.shift();
    if (!/^[0-9]+$/.test(limit)) throw Error("invalid step budget");
    const budget = Number(limit);
    if (!Number.isSafeInteger(budget) || budget <= 0) throw Error("invalid step budget");
    const addresses = lines.map(line => octal(line, half));
    // A compiler test may use an isolated PDP10_PREFIX containing only
    // bin and lib links. Resolve installed data next to the real runner.
    const bin = path.dirname(fs.realpathSync(process.argv[1]));
    const prefix = path.basename(bin) === "bin" ? path.dirname(bin) : process.env.PDP10_PREFIX;
    if (!prefix) throw Error("PDP10_PREFIX must be set");
    let machine;
    if (backend === "pdp10-js")
        machine = ki10(path.resolve(process.env.P10RUN_PDP10_JS || path.join(prefix, "share/pdp10-js")));
    else if (backend === "pcjs")
        machine = await ka10(path.resolve(process.env.P10RUN_PCJS || path.join(prefix, "share/pcjs")));
    else throw Error("unknown JavaScript backend");
    try {
        loadAbsolute(machine, image, base, entry);
        machine.start(entry);
        let cycles = 0, reason = null;
        while (!reason && !machine.atLowCore() && cycles < budget) {
            reason = machine.step();
            ++cycles;
        }
        reason ||= machine.atLowCore() ? "LOW_CORE" : "STEP_LIMIT";
        if (machine.finishProfile) machine.finishProfile(reason, cycles);
        console.log("P10RUN_STOP_V1", reason, fmt(machine.pc(), 6), cycles);
        for (let i = 0; i < addresses.length; ++i) {
            const a = addresses[i];
            console.log("P10RUN_WORD_V1", i, fmt(a, 6), fmt(machine.read(a), 12));
        }
    } finally {
        machine.close();
    }
}

if (process.argv.length !== 4) {
    console.error("usage: p10run-js pdp10-js|pcjs request");
    process.exitCode = 125;
} else {
    runBatch(process.argv[2], process.argv[3]).catch(error => {
        console.error("batch backend: " + error.message);
        process.exitCode = 125;
    });
}
