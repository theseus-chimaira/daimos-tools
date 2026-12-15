"use strict";

// DEC-10-HGAA-D (May 1968), pp. 2-34--2-41.
// Only price paths whose timing and arithmetic are independently
// established. Positive normalized operands avoid uncertain signed
// hardware normalization/rounding paths. No extra guest reads.
const base = 2 ** 27;
const half = base / 2;
const bigBase = BigInt(base);
const bigHalf = BigInt(half);

function split(word) {
    if (!Number.isSafeInteger(word) || word <= 0 || word >= 2 ** 35)
        return null;
    return {exp: Math.floor(word / base), frac: word % base};
}

// Exact rational fraction in units of one fraction LSB. The returned
// count includes left normalization shifts only, as in the DEC tables.
function normalize(num, den, exp, rounded) {
    if (num <= 0n) return null;
    let left = 0;
    while (num >= bigBase * den) {
        den *= 2n;
        ++exp;
    }
    while (num < bigHalf * den) {
        num *= 2n;
        --exp;
        ++left;
    }
    let fraction = num / den;
    const round = rounded && 2n * (num % den) >= den;
    if (round) ++fraction;
    // The extra normalization after rounding is not priced here.
    if (fraction >= bigBase || exp < 0 || exp > 255) return null;
    return {word: exp * base + Number(fraction), left, round};
}

function fractionTransitions(frac) {
    // Implicit zero below the LSB and positive sign above bit 9.
    let prev = 0, count = 0;
    for (let i = 0; i < 28; ++i) {
        const bit = frac % 2;
        if (bit !== prev) ++count;
        prev = bit;
        frac = Math.floor(frac / 2);
    }
    return count;
}

function scaleCost(ea, word, result) {
    const a = split(word);
    if (!a || !a.frac) return null;
    const scale = ea >= 2 ** 17 ? ea - 2 ** 18 : ea;
    if (scale < -256 || scale > 255) return null;
    const n = normalize(BigInt(a.frac), 1n, a.exp + scale, false);
    return n && n.word === result ? 2750 + 250 * n.left : null;
}

function arithmeticCost(op, ea, aw, bw, result) {
    const a = split(aw), b = split(bw);
    if (!a || !b || a.frac < half || b.frac < half) return null;
    const mode = op & 7, rounded = !!(mode & 4);
    if (mode === 1) return null; // long forms
    const dest = mode & 3;
    const immediate = mode === 5;
    const group = (op >> 3) & 3;
    const saving = !immediate && ea < 16 ? [340,0,800,800][dest] : 0;
    let n, cost;
    if (group < 2) {
        const d = Math.abs(a.exp - b.exp);
        // Beyond the manual's ordinary exponent-alignment range,
        // leave timing unpriced rather than infer an early-out.
        if (d > 63) return null;
        const exp = Math.max(a.exp, b.exp);
        const low = Math.min(a.exp, b.exp);
        const den = 1n << BigInt(d);
        const x = BigInt(a.frac) << BigInt(a.exp - low);
        const y = BigInt(b.frac) << BigInt(b.exp - low);
        n = normalize(group === 0 ? x + y : x - y, den, exp, rounded);
        if (!n) return null;
        // The text gives 150 ns/left shift for rounded subtract,
        // whereas C5 implies 250 ns. Do not resolve that conflict
        // by selecting an arbitrary value.
        if (group === 1 && rounded && n.left) return null;
        cost = [4460,3700,5430,5430][dest] + 180 * group +
            150 * d + 250 * n.left + (n.round ? 960 : 0);
    } else if (group === 2) {
        n = normalize(BigInt(a.frac) * BigInt(b.frac), bigBase,
            a.exp + b.exp - 128, rounded);
        // The normalized-operand baseline does not separately
        // identify the optional product normalization shift.
        if (!n || n.left) return null;
        cost = [8470,7710,9440,9440][dest] +
            130 * fractionTransitions(b.frac) + (n.round ? 960 : 0);
    } else {
        n = normalize(BigInt(a.frac) * bigBase, BigInt(b.frac),
            a.exp - b.exp + 128, rounded);
        if (!n) return null;
        // Normalized division already includes the rounding bit.
        cost = [14100,13300,15100,15100][dest];
    }
    return n.word === result ? cost - saving : null;
}

module.exports = {scaleCost, arithmeticCost};
