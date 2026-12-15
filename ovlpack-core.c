#include "ovlpack-core.h"

static word checksum_step(word h, word v)
{
    return (((((h << 5) | (h >> 31)) & MASK) ^ v) + 010001UL) & MASK;
}

void ovl_hash_word(struct ovlhash *s, word v)
{
    unsigned int i;
    for (i = 0U; i < 8U; ++i) {
        ovlhash_byte(s, (unsigned int)(v & 255UL));
        v >>= 8;
    }
}

/* Read one payload with bounded storage. A caller can optionally copy
 * it to a bundle and include it in the existing identity hash. */
static const char *payload(ovl_file in, word words, word *checksum,
    int copy, ovl_file out, struct ovlhash *sha, word *buf)
{
    word h;
    unsigned int n, i;

    h = 1UL;
    while (words != 0UL) {
        n = words > OVL_IO_WORDS ? OVL_IO_WORDS : (unsigned int)words;
        if (ovl_read(in, buf, n) != 0)
            return "short or noncanonical container word";
        for (i = 0U; i < n; ++i) {
            if (checksum != 0)
                h = checksum_step(h, buf[i]);
            if (sha != 0)
                ovl_hash_word(sha, buf[i]);
        }
        if (copy && ovl_write(out, buf, n) != 0)
            return "word write failed";
        words -= n;
    }
    if (checksum != 0)
        *checksum = h;
    return 0;
}

const char *ovl_dxr_layout(ovl_file f, int resident, struct layout *l,
    word *checksum)
{
    word h[3], buf[OVL_IO_WORDS], remaining;
    unsigned int n, i;
    const char *err;

    if (ovl_read(f, h, 3U) != 0)
        return "short or noncanonical container word";
    if ((h[0] >> 18) != DXR)
        return "invalid DXR magic";
    l->entry = h[0] & HALF;
    l->image = h[1] >> 18;
    l->bss = h[1] & 077777UL;
    l->text = h[2] >> 18;
    l->stack = h[2] & HALF;
    if (!l->image || l->text > l->image || !l->stack || l->stack > 1024UL)
        return "invalid DXR extent";
    if (resident) {
        if (h[1] & (HALF ^ 077777UL))
            return "resident must be private";
    } else if (l->entry >= l->image || l->bss || l->text != l->image)
        return "overlay must contain fixed-base TEXT only";
    remaining = (l->image + 35UL) / 36UL;
    l->words = 3UL + l->image + remaining;
    err = payload(f, l->image, checksum, 0, f, 0, buf);
    if (err != 0)
        return err;
    while (remaining != 0UL) {
        n = remaining > OVL_IO_WORDS ? OVL_IO_WORDS : (unsigned int)remaining;
        if (ovl_read(f, buf, n) != 0)
            return "short or noncanonical container word";
        for (i = 0U; i < n; ++i)
            if (buf[i] != 0UL)
                return "DXR contains relocation bits";
        remaining -= n;
    }
    if (ovl_end(f) != 0)
        return "unexpected file tail";
    l->extent = l->base = l->manifest = 0UL;
    return 0;
}

const char *ovl_resident_layout(struct layout *l, word origin, word mark,
    word base, word cap, unsigned int count, int dynamic)
{
    if (origin != ORIGIN || mark < ORIGIN)
        return "resident must have origin 020 and a valid manifest";
    l->manifest = mark - ORIGIN + 3UL;
    if (l->manifest + HEADER + count * RECORD > l->image + 3UL)
        return "manifest outside resident image";
    l->extent = (ORIGIN + l->image + l->bss + l->stack + 1023UL) & ~1023UL;
    l->base = dynamic ? l->extent : base;
    if (!cap || l->base >= 040000UL || cap > 040000UL - l->base)
        return "overlay window exceeds logical limit";
    if (!dynamic && (l->base < ORIGIN + l->image ||
        l->base + cap > ORIGIN + l->image + l->bss))
        return "window outside resident BSS";
    if (dynamic)
        l->extent = (l->base + cap + 1023UL) & ~1023UL;
    return 0;
}

const char *ovl_directory(word *manifest, const unsigned int *order,
    unsigned int count, word base, word cap)
{
    unsigned int i;
    word pos, *r;

    pos = HEADER;
    for (i = 0U; i < count; ++i) {
        r = manifest + HEADER + order[i] * RECORD;
        pos += RECORD;
        r[0] = pos;
        pos += r[1];
    }
    if (pos > HALF)
        return "bundle too large";
    manifest[0] = MAGIC;
    manifest[2] = (base << 18) | cap;
    manifest[3] = ((word)count << 18) | pos;
    return 0;
}

const char *ovl_emit_payload(ovl_file in, ovl_file out, const word *record,
    struct ovlhash *sha)
{
    unsigned int i;
    word sum, buf[OVL_IO_WORDS];
    const char *err;

    if (ovl_write(out, record, RECORD) != 0)
        return "word write failed";
    for (i = 0U; i < RECORD; ++i)
        ovl_hash_word(sha, record[i]);
    if (ovl_seek(in, 3UL) != 0)
        return "word seek failed";
    err = payload(in, record[1], &sum, 1, out, sha, buf);
    if (err != 0)
        return err;
    return sum == record[3] ? 0 : "overlay changed while packing";
}

const char *ovl_bundle_header(ovl_file f, word *manifest)
{
    unsigned int count;
    if (ovl_read(f, manifest, HEADER) != 0)
        return "short or noncanonical container word";
    count = (unsigned int)(manifest[3] >> 18);
    if (manifest[0] != MAGIC || !count || count > MAX_COUNT ||
        !(manifest[2] & HALF) || (manifest[3] & HALF) <= HEADER + count * RECORD)
        return "invalid bundle header";
    return 0;
}

const char *ovl_verify_payloads(ovl_file f, word *manifest,
    const unsigned int *order, const word *limits)
{
    unsigned int i, j, count;
    word pos, total, *r, sum, buf[OVL_IO_WORDS];
    const char *err;

    count = (unsigned int)(manifest[3] >> 18);
    total = manifest[3] & HALF;
    pos = HEADER;
    for (i = 0U; i < count; ++i) {
        j = order[i];
        r = manifest + HEADER + j * RECORD;
        if (ovl_read(f, r, RECORD) != 0)
            return "short or noncanonical container word";
        pos += RECORD;
        if (r[0] != pos || !r[1] || r[1] > limits[j] ||
            r[2] >= r[1] || pos + r[1] > total)
            return "invalid bundle extent";
        err = payload(f, r[1], &sum, 0, f, 0, buf);
        if (err != 0)
            return err;
        if (sum != r[3])
            return "invalid bundle checksum";
        pos += r[1];
    }
    if (pos != total || ovl_end(f) != 0)
        return "unexpected bundle tail";
    return 0;
}

const char *ovl_verify_relink(ovl_file a, ovl_file b,
    const struct layout *l, const word *manifest)
{
    word x[OVL_IO_WORDS], y[OVL_IO_WORDS], pos, idx, end;
    unsigned int n, i;

    end = l->manifest + HEADER + (manifest[3] >> 18) * RECORD;
    pos = 0UL;
    while (pos < l->words) {
        n = l->words - pos > OVL_IO_WORDS ?
            OVL_IO_WORDS : (unsigned int)(l->words - pos);
        if (ovl_read(a, x, n) != 0 || ovl_read(b, y, n) != 0)
            return "short or noncanonical container word";
        for (i = 0U; i < n; ++i) {
            idx = pos + i;
            if (idx >= l->manifest && idx < end) {
                if (x[i] || y[i] != manifest[idx - l->manifest])
                    return "incorrect resident manifest";
            } else if (x[i] != y[i])
                return "resident relink changed more than manifest words";
        }
        pos += n;
    }
    if (ovl_end(a) != 0 || ovl_end(b) != 0)
        return "unexpected file tail";
    return 0;
}
