#include "dobj.h"

#include <stdlib.h>
#include <string.h>
#include "p10-host.h"

#define HALF_MASK 0777777ULL
#define DOBJ_MAGIC_TEXT "DOBJ1 "
#define DOBJ_MAGIC_ADDR30 "DOBJ2 "
#define DOBJ_MAGIC_WORD36 "DOBJ3 "
#define DOBJ_MAGIC_ABI_SUFFIX 041ULL
#define DOBJ_MAGIC_WEAK_SUFFIX 067ULL
#define DOBJ_MAGIC_WEAK_ABI_SUFFIX 070ULL
#define DOBJ_MAGIC_REGION_SUFFIX 062ULL /* R */
#define DARC_MAGIC_TEXT "DARC1 "

static struct dobj_word sixbit_word(const char *s)
{
    struct dobj_word w;
    p10_ulong v[6];
    int i;

    for (i = 0; i < 6; i++) {
        unsigned int ch;
        ch = (unsigned int)(unsigned char)s[i];
        if (ch < 040U || ch > 0137U)
            ch = 040U;
        v[i] = (p10_ulong)(ch - 040U) & 077ULL;
    }
    w.lh = (v[0] << 12) | (v[1] << 6) | v[2];
    w.rh = (v[3] << 12) | (v[4] << 6) | v[5];
    return w;
}

static int word_equal(struct dobj_word a, struct dobj_word b)
{
    return a.lh == b.lh && a.rh == b.rh;
}

void dobj_word_zero(struct dobj_word *w)
{
    w->lh = 0ULL;
    w->rh = 0ULL;
}

struct dobj_word dobj_word_halves(p10_ulong lh, p10_ulong rh)
{
    struct dobj_word w;
    w.lh = lh & HALF_MASK;
    w.rh = rh & HALF_MASK;
    return w;
}

int dobj_word_is_zero(struct dobj_word w)
{
    return w.lh == 0ULL && w.rh == 0ULL;
}

int dobj_word_addend18(struct dobj_word w, p10_long *value)
{
    p10_ulong rh;
    rh = w.rh & HALF_MASK;
    if (w.lh == 0ULL) {
        *value = (p10_long)rh;
        return 0;
    }
    if (w.lh == HALF_MASK && (rh & 0400000ULL) != 0ULL) {
        *value = (p10_long)rh - 01000000LL;
        return 0;
    }
    return -1;
}

/* ADDR30 uses a signed 36-bit addend with magnitude at most 2^30-1.
 * Keep arithmetic within a 32-bit signed host long. */
int dobj_word_addend30(struct dobj_word w, p10_long *value)
{
    p10_ulong low;
    if (w.lh > HALF_MASK || w.rh > HALF_MASK)
        return -1;
    low = ((w.lh & 07777ULL) << 18) | w.rh;
    if (w.lh <= 07777ULL) {
        *value = (p10_long)low;
        return 0;
    }
    if ((w.lh & 0770000ULL) == 0770000ULL && low != 0ULL) {
        *value = (p10_long)low - 010000000000LL;
        return 0;
    }
    return -1;
}

int dobj_read_word(FILE *f, struct dobj_word *w)
{
    unsigned char b[8];
    p10_ulong lo;
    p10_ulong hi;

    if (fread(b, 1U, 8U, f) != 8U)
        return -1;
    lo = (p10_ulong)b[0] |
         ((p10_ulong)b[1] << 8) |
         ((p10_ulong)b[2] << 16) |
         ((p10_ulong)b[3] << 24);
    hi = (p10_ulong)b[4] |
         ((p10_ulong)b[5] << 8) |
         ((p10_ulong)b[6] << 16) |
         ((p10_ulong)b[7] << 24);
    if ((hi & ~017ULL) != 0ULL)
        return -1;
    w->rh = lo & HALF_MASK;
    w->lh = ((lo >> 18) | (hi << 14)) & HALF_MASK;
    return 0;
}

int dobj_write_word(FILE *f, struct dobj_word w)
{
    unsigned char b[8];
    p10_ulong lo;
    p10_ulong hi;

    w.lh &= HALF_MASK;
    w.rh &= HALF_MASK;
    lo = w.rh | ((w.lh & 037777ULL) << 18);
    hi = w.lh >> 14;
    b[0] = (unsigned char)(lo & 0377ULL);
    b[1] = (unsigned char)((lo >> 8) & 0377ULL);
    b[2] = (unsigned char)((lo >> 16) & 0377ULL);
    b[3] = (unsigned char)((lo >> 24) & 0377ULL);
    b[4] = (unsigned char)(hi & 0377ULL);
    b[5] = (unsigned char)((hi >> 8) & 0377ULL);
    b[6] = (unsigned char)((hi >> 16) & 0377ULL);
    b[7] = (unsigned char)((hi >> 24) & 0377ULL);
    return fwrite(b, 1U, 8U, f) == 8U ? 0 : -1;
}

static p10_ulong name_words(p10_ulong len)
{
    return (len + 3ULL) / 4ULL;
}

static int write_name(FILE *f, const char *name)
{
    p10_ulong len;
    p10_ulong i;

    len = (p10_ulong)strlen(name);
    for (i = 0ULL; i < name_words(len); i++) {
        struct dobj_word w;
        p10_ulong j;
        dobj_word_zero(&w);
        for (j = 0ULL; j < 4ULL; j++) {
            p10_ulong p;
            unsigned int ch;
            p = i * 4ULL + j;
            if (p >= len)
                break;
            ch = (unsigned int)(unsigned char)name[p] & 0177U;
            if (j == 0ULL)
                w.lh |= ((p10_ulong)ch) << 9;
            else if (j == 1ULL)
                w.lh |= (p10_ulong)ch;
            else if (j == 2ULL)
                w.rh |= ((p10_ulong)ch) << 9;
            else
                w.rh |= (p10_ulong)ch;
        }
        if (dobj_write_word(f, w) != 0)
            return -1;
    }
    return 0;
}

static int read_name(FILE *f, char *name, p10_ulong len)
{
    p10_ulong i;
    p10_ulong pos;

    if (len > DOBJ_NAME_MAX)
        return -1;
    pos = 0ULL;
    for (i = 0ULL; i < name_words(len); i++) {
        struct dobj_word w;
        p10_ulong v[4];
        int j;
        if (dobj_read_word(f, &w) != 0)
            return -1;
        v[0] = (w.lh >> 9) & 0777ULL;
        v[1] = w.lh & 0777ULL;
        v[2] = (w.rh >> 9) & 0777ULL;
        v[3] = w.rh & 0777ULL;
        for (j = 0; j < 4 && pos < len; j++)
            name[pos++] = (char)(v[j] & 0177ULL);
    }
    name[len] = 0;
    return 0;
}

static void object_zero(struct dobj_object *obj)
{
    memset(obj, 0, sizeof(*obj));
}

void dobj_free(struct dobj_object *obj)
{
    free(obj->text);
    free(obj->data);
    free(obj->symbols);
    free(obj->relocs);
    free(obj->regions);
    object_zero(obj);
}

static void *xarray(p10_ulong n, size_t size)
{
    if (n == 0ULL)
        return NULL;
    if (n > 1000000ULL)
        return NULL;
    return calloc((size_t)n, size);
}

/* DOBJ2 predates the sorted DOBJ3 contract. Track ownership of the
 * two halves with two bits per stored word, without sorting or changing
 * the archive member's relocation order. */
static int addr30_relocations_valid(const struct dobj_object *obj)
{
    p10_ulong i, count, site;
    unsigned char *used;
    int valid = 0;
    if (obj->text_words > HALF_MASK || obj->data_words > HALF_MASK ||
        obj->bss_words > HALF_MASK || obj->symbol_count > HALF_MASK ||
        obj->reloc_count > HALF_MASK || obj->entry_symbol > obj->symbol_count)
        return 0;
    if (!obj->reloc_count)
        return 1;
    count = obj->text_words + obj->data_words;
    used = calloc((size_t)((count + 3ULL) / 4ULL + 1ULL), 1U);
    if (!used)
        return 0;
    for (i = 0; i < obj->reloc_count; ++i) {
        const struct dobj_reloc *r = &obj->relocs[i];
        struct dobj_word word;
        unsigned int mask, shift;
        p10_long addend;
        int global = r->type == DOBJ_RELOC_LOCAL_ADDR30 ||
                     r->type == DOBJ_RELOC_SYMBOL_ADDR30;
        if (r->type < DOBJ_RELOC_LOCAL_RH18 ||
            r->type > DOBJ_RELOC_SYMBOL_ADDR30)
            goto done;
        if (r->loc_sec == DOBJ_SEC_TEXT && r->offset < obj->text_words) {
            site = r->offset;
            word = obj->text[r->offset];
        } else if (r->loc_sec == DOBJ_SEC_DATA && r->offset < obj->data_words) {
            site = obj->text_words + r->offset;
            word = obj->data[r->offset];
        } else
            goto done;
        if (r->type & 1) {
            if (r->target_sec < DOBJ_SEC_TEXT || r->target_sec > DOBJ_SEC_BSS ||
                r->symbol != 0ULL)
                goto done;
        } else if (r->target_sec != DOBJ_SEC_ABS ||
                   r->symbol == 0ULL || r->symbol > obj->symbol_count)
            goto done;
        if (global) {
            if ((word.lh & 07777ULL) || word.rh ||
                dobj_word_addend30(r->addend, &addend) != 0)
                goto done;
            mask = 3U;
        } else {
            if (dobj_word_addend18(r->addend, &addend) != 0)
                goto done;
            mask = r->type <= DOBJ_RELOC_SYMBOL_RH18 ? 1U : 2U;
            if ((mask == 1U && word.rh) || (mask == 2U && word.lh))
                goto done;
        }
        shift = (unsigned int)(site % 4ULL) * 2U;
        mask <<= shift;
        if (used[site / 4ULL] & mask)
            goto done;
        used[site / 4ULL] |= (unsigned char)mask;
    }
    valid = 1;
done:
    free(used);
    return valid;
}

/* DOBJ3 uses sorted relocation sites, allowing a bounded streaming
 * validator on the native side. A whole-word fixup owns both halves.
 * DOBJ1 retains its existing acceptance rules. */
static int relocations_valid(const struct dobj_object *obj)
{
    p10_ulong i, site, prev = 0ULL;
    unsigned int mask, used = 0U;
    int extended = obj->format == DOBJ_FORMAT_WORD36;
    if (obj->format == DOBJ_FORMAT_ADDR30)
        return addr30_relocations_valid(obj);
    if (obj->format != 0 && !extended)
        return 0;
    if (extended && (obj->text_words > HALF_MASK ||
        obj->data_words > HALF_MASK || obj->bss_words > HALF_MASK ||
        obj->symbol_count > HALF_MASK || obj->reloc_count > HALF_MASK ||
        obj->entry_symbol > obj->symbol_count))
        return 0;
    for (i = 0ULL; i < obj->reloc_count; ++i) {
        const struct dobj_reloc *r = &obj->relocs[i];
        if (r->type < DOBJ_RELOC_LOCAL_RH18 ||
            (r->type > DOBJ_RELOC_SYMBOL_LH18 &&
             !(extended && r->type == DOBJ_RELOC_WORD36)))
            return 0;
        if (r->target_sec == DOBJ_SEC_WEAK_PTR &&
            (r->type != DOBJ_RELOC_SYMBOL_RH18 || r->symbol == 0ULL ||
             r->symbol > obj->symbol_count ||
             !DOBJ_SYMBOL_WEAK(obj->symbols[r->symbol - 1ULL].kind)))
            return 0;
        if (!extended)
            continue;
        if ((r->loc_sec != DOBJ_SEC_TEXT && r->loc_sec != DOBJ_SEC_DATA) ||
            r->offset >= (r->loc_sec == DOBJ_SEC_TEXT ?
                           obj->text_words : obj->data_words))
            return 0;
        site = ((p10_ulong)r->loc_sec << 18) | r->offset;
        if (site < prev)
            return 0;
        if (site != prev)
            used = 0U;
        mask = r->type == DOBJ_RELOC_WORD36 || r->target_sec == DOBJ_SEC_WEAK_PTR ? 3U :
            r->type <= DOBJ_RELOC_SYMBOL_RH18 ? 1U : 2U;
        if (used & mask)
            return 0;
        used |= mask;
        prev = site;
        if (r->type == DOBJ_RELOC_WORD36) {
            p10_ulong limit;
            if (r->addend.lh > HALF_MASK || r->addend.rh > HALF_MASK)
                return 0;
            if (r->target_sec == DOBJ_SEC_ABS) {
                if (r->symbol == 0ULL || r->symbol > obj->symbol_count)
                    return 0;
            } else {
                switch (r->target_sec) {
                case DOBJ_SEC_TEXT: limit = obj->text_words; break;
                case DOBJ_SEC_DATA: limit = obj->data_words; break;
                case DOBJ_SEC_BSS: limit = obj->bss_words; break;
                default: return 0;
                }
                /* A section-end anchor is valid, including empty sections. */
                if (r->symbol > limit || r->symbol > HALF_MASK)
                    return 0;
            }
        }
    }
    return 1;
}

/* DOBJ1R/DOBJ3R appends one LH=start, RH=length word per TEXT region.
 * Regions must be nonempty, ordered and disjoint. */
static int regions_valid(const struct dobj_object *obj)
{
    p10_ulong i, end = 0ULL;
    if (!obj->region_count)
        return 1;
    if ((obj->format != 0 && obj->format != DOBJ_FORMAT_WORD36) || !obj->regions ||
        obj->region_count > HALF_MASK || obj->text_words > HALF_MASK)
        return 0;
    for (i = 0ULL; i < obj->region_count; ++i) {
        const struct dobj_region *r = &obj->regions[i];
        if (r->start < end || r->start >= obj->text_words ||
            !r->words || r->words > obj->text_words - r->start)
            return 0;
        end = r->start + r->words;
    }
    return 1;
}

int dobj_read(FILE *f, struct dobj_object *obj)
{
    struct dobj_word h[5];
    struct dobj_word magic;
    p10_ulong i, suffix;
    int weak_format, region_format;

    object_zero(obj);
    for (i = 0ULL; i < 5ULL; i++)
        if (dobj_read_word(f, &h[i]) != 0)
            return -1;
    /* The A suffix distinguishes tagged files from legacy readers. */
    suffix = h[0].rh & 077ULL;
    region_format = suffix == DOBJ_MAGIC_REGION_SUFFIX;
    weak_format = suffix == DOBJ_MAGIC_WEAK_SUFFIX ||
                  suffix == DOBJ_MAGIC_WEAK_ABI_SUFFIX || region_format;
    if (suffix == DOBJ_MAGIC_ABI_SUFFIX || suffix == DOBJ_MAGIC_WEAK_ABI_SUFFIX || region_format) {
        if (h[3].rh != DOBJ_ABI_NATIVE71 && h[3].rh != DOBJ_ABI_RAW72 &&
            !(region_format && h[3].rh == 0ULL))
            return -1;
        obj->integer_abi = (int)h[3].rh;
        h[0].rh &= ~077ULL;
    } else if (h[3].rh != 0ULL)
        return -1;
    if (weak_format) h[0].rh &= ~077ULL;
    magic = sixbit_word(DOBJ_MAGIC_TEXT);
    if (!word_equal(h[0], magic)) {
        if (word_equal(h[0], sixbit_word(DOBJ_MAGIC_ADDR30)))
            obj->format = DOBJ_FORMAT_ADDR30;
        else if (word_equal(h[0], sixbit_word(DOBJ_MAGIC_WORD36)))
            obj->format = DOBJ_FORMAT_WORD36;
        else
            return -1;
    }
    obj->text_words = h[1].lh;
    obj->data_words = h[1].rh;
    obj->bss_words = h[2].lh;
    obj->symbol_count = h[2].rh;
    obj->reloc_count = h[3].lh;
    obj->entry_symbol = h[4].rh;
    if (region_format) {
        if ((obj->format != 0 && obj->format != DOBJ_FORMAT_WORD36) || !h[4].lh)
            return -1;
        obj->region_count = h[4].lh;
    }
    obj->text = (struct dobj_word *)xarray(obj->text_words, sizeof(*obj->text));
    obj->data = (struct dobj_word *)xarray(obj->data_words, sizeof(*obj->data));
    obj->symbols = (struct dobj_symbol *)xarray(obj->symbol_count, sizeof(*obj->symbols));
    obj->relocs = (struct dobj_reloc *)xarray(obj->reloc_count, sizeof(*obj->relocs));
    obj->regions = (struct dobj_region *)xarray(obj->region_count, sizeof(*obj->regions));
    if ((obj->text_words && !obj->text) || (obj->data_words && !obj->data) ||
        (obj->symbol_count && !obj->symbols) || (obj->reloc_count && !obj->relocs) ||
        (obj->region_count && !obj->regions)) {
        dobj_free(obj);
        return -1;
    }
    for (i = 0ULL; i < obj->text_words; i++)
        if (dobj_read_word(f, &obj->text[i]) != 0) goto bad;
    for (i = 0ULL; i < obj->data_words; i++)
        if (dobj_read_word(f, &obj->data[i]) != 0) goto bad;
    for (i = 0ULL; i < obj->symbol_count; i++) {
        struct dobj_word s0;
        p10_ulong len;
        if (dobj_read_word(f, &s0) != 0 ||
            dobj_read_word(f, &obj->symbols[i].value) != 0) goto bad;
        obj->symbols[i].kind = (int)((s0.lh >> 15) & 07ULL);
        obj->symbols[i].sec = (int)((s0.lh >> 12) & 07ULL);
        if (obj->symbols[i].kind < DOBJ_SYM_DEF ||
            obj->symbols[i].kind > (weak_format ? DOBJ_SYM_WEAK_UNDEF : DOBJ_SYM_UNDEF) ||
            obj->symbols[i].sec > DOBJ_SEC_BSS ||
            (!DOBJ_SYMBOL_DEFINED(obj->symbols[i].kind) &&
             (obj->symbols[i].sec != DOBJ_SEC_ABS ||
              !dobj_word_is_zero(obj->symbols[i].value)))) goto bad;
        len = s0.lh & 077ULL;
        if (read_name(f, obj->symbols[i].name, len) != 0) goto bad;
    }
    for (i = 0ULL; i < obj->reloc_count; i++) {
        struct dobj_word r0, r1;
        if (dobj_read_word(f, &r0) != 0 || dobj_read_word(f, &r1) != 0 ||
            dobj_read_word(f, &obj->relocs[i].addend) != 0) goto bad;
        obj->relocs[i].loc_sec = (int)((r0.lh >> 15) & 07ULL);
        obj->relocs[i].type = (int)((r0.lh >> 12) & 07ULL);
        if (obj->format != 0 &&
            ((r0.lh & 0777ULL) != 0ULL || r1.lh != 0ULL)) goto bad;
        obj->relocs[i].target_sec = (int)((r0.lh >> 9) & 07ULL);
        obj->relocs[i].offset = r0.rh;
        obj->relocs[i].symbol = r1.rh;
    }
    for (i = 0ULL; i < obj->region_count; ++i) {
        struct dobj_word w;
        if (dobj_read_word(f, &w) != 0) goto bad;
        obj->regions[i].start = w.lh;
        obj->regions[i].words = w.rh;
    }
    if (obj->entry_symbol > obj->symbol_count || !relocations_valid(obj) ||
        !regions_valid(obj))
        goto bad;
    return 0;
bad:
    dobj_free(obj);
    return -1;
}

int dobj_write(FILE *f, const struct dobj_object *obj)
{
    struct dobj_word h[5];
    p10_ulong i;

    int weak_format = 0;
    /* Validate before writing any bytes, including in-memory objects. */
    for (i = 0ULL; i < obj->symbol_count; i++) {
        int kind = obj->symbols[i].kind;
        if (kind < DOBJ_SYM_DEF || kind > DOBJ_SYM_WEAK_UNDEF)
            return -1;
        if (DOBJ_SYMBOL_WEAK(kind)) weak_format = 1;
    }
    if (!relocations_valid(obj) || !regions_valid(obj))
        return -1;
    if (obj->integer_abi != DOBJ_ABI_UNSPECIFIED &&
        obj->integer_abi != DOBJ_ABI_NATIVE71 && obj->integer_abi != DOBJ_ABI_RAW72)
        return -1;
    h[0] = sixbit_word(obj->format == DOBJ_FORMAT_WORD36 ?
                       DOBJ_MAGIC_WORD36 : obj->format == DOBJ_FORMAT_ADDR30 ?
                       DOBJ_MAGIC_ADDR30 : DOBJ_MAGIC_TEXT);
    if (obj->region_count)
        h[0].rh |= DOBJ_MAGIC_REGION_SUFFIX;
    else if (weak_format)
        h[0].rh |= obj->integer_abi != DOBJ_ABI_UNSPECIFIED ?
                   DOBJ_MAGIC_WEAK_ABI_SUFFIX : DOBJ_MAGIC_WEAK_SUFFIX;
    else if (obj->integer_abi != DOBJ_ABI_UNSPECIFIED)
        h[0].rh |= DOBJ_MAGIC_ABI_SUFFIX;
    h[1] = dobj_word_halves(obj->text_words, obj->data_words);
    h[2] = dobj_word_halves(obj->bss_words, obj->symbol_count);
    h[3] = dobj_word_halves(obj->reloc_count, (p10_ulong)obj->integer_abi);
    h[4] = dobj_word_halves(obj->region_count, obj->entry_symbol);
    for (i = 0ULL; i < 5ULL; i++)
        if (dobj_write_word(f, h[i]) != 0) return -1;
    for (i = 0ULL; i < obj->text_words; i++)
        if (dobj_write_word(f, obj->text[i]) != 0) return -1;
    for (i = 0ULL; i < obj->data_words; i++)
        if (dobj_write_word(f, obj->data[i]) != 0) return -1;
    for (i = 0ULL; i < obj->symbol_count; i++) {
        struct dobj_word s0;
        p10_ulong len;
        len = (p10_ulong)strlen(obj->symbols[i].name);
        if (len > DOBJ_NAME_MAX) return -1;
        s0 = dobj_word_halves(((p10_ulong)obj->symbols[i].kind << 15) |
                              ((p10_ulong)obj->symbols[i].sec << 12) | len,
                              0ULL);
        if (dobj_write_word(f, s0) != 0 ||
            dobj_write_word(f, obj->symbols[i].value) != 0 ||
            write_name(f, obj->symbols[i].name) != 0) return -1;
    }
    for (i = 0ULL; i < obj->reloc_count; i++) {
        struct dobj_word r0, r1;
        r0 = dobj_word_halves(((p10_ulong)obj->relocs[i].loc_sec << 15) |
                              ((p10_ulong)obj->relocs[i].type << 12) |
                              ((p10_ulong)obj->relocs[i].target_sec << 9),
                              obj->relocs[i].offset);
        r1 = dobj_word_halves(0ULL, obj->relocs[i].symbol);
        if (dobj_write_word(f, r0) != 0 || dobj_write_word(f, r1) != 0 ||
            dobj_write_word(f, obj->relocs[i].addend) != 0) return -1;
    }
    for (i = 0ULL; i < obj->region_count; ++i)
        if (dobj_write_word(f, dobj_word_halves(obj->regions[i].start,
                            obj->regions[i].words)) != 0) return -1;
    return 0;
}

static int probe_magic(FILE *f, const char *text)
{
    p10_long pos;
    struct dobj_word got;
    struct dobj_word want;
    int ok;

    pos = ftell(f);
    if (pos < 0LL) return 0;
    ok = dobj_read_word(f, &got) == 0;
    if (fseek(f, pos, SEEK_SET) != 0) return 0;
    if (!ok) return 0;
    want = sixbit_word(text);
    return word_equal(got, want);
}

int dobj_is_object(FILE *f)
{
    return probe_magic(f, DOBJ_MAGIC_TEXT) ||
           probe_magic(f, DOBJ_MAGIC_ADDR30) ||
           probe_magic(f, DOBJ_MAGIC_WORD36) ||
           probe_magic(f, "DOBJ1A") || probe_magic(f, "DOBJ2A") ||
           probe_magic(f, "DOBJ3A") || probe_magic(f, "DOBJ1W") ||
           probe_magic(f, "DOBJ2W") || probe_magic(f, "DOBJ3W") ||
           probe_magic(f, "DOBJ1X") || probe_magic(f, "DOBJ2X") ||
           probe_magic(f, "DOBJ3X") || probe_magic(f, "DOBJ1R") ||
           probe_magic(f, "DOBJ3R");
}
int dobj_is_archive(FILE *f) { return probe_magic(f, DARC_MAGIC_TEXT); }

static p10_ulong object_word_count(const struct dobj_object *obj)
{
    p10_ulong n;
    p10_ulong i;
    n = 5ULL + obj->text_words + obj->data_words + obj->reloc_count * 3ULL +
        obj->region_count;
    for (i = 0ULL; i < obj->symbol_count; i++)
        n += 2ULL + name_words((p10_ulong)strlen(obj->symbols[i].name));
    return n;
}

int dobj_archive_write(FILE *out, struct dobj_object *objects,
                       p10_ulong count)
{
    p10_ulong index_count;
    p10_ulong index_words;
    p10_ulong member_base;
    p10_ulong member_off;
    p10_ulong last_indexed;
    p10_ulong i, j;
    struct dobj_word h;

    last_indexed = 0ULL;
    index_count = 0ULL;
    index_words = 0ULL;
    for (i = 0ULL; i < count; i++) {
        for (j = 0ULL; j < objects[i].symbol_count; j++) {
            if (!DOBJ_SYMBOL_DEFINED(objects[i].symbols[j].kind))
                continue;
            last_indexed = i + 1ULL;
            index_count++;
            index_words += 1ULL + name_words((p10_ulong)strlen(objects[i].symbols[j].name));
        }
    }
    if (index_count > HALF_MASK || count > HALF_MASK)
        return -1;
    /* Check every encoded length and index offset before writing. */
    member_off = 2ULL + index_words;
    for (i = 0ULL; i < count; i++) {
        p10_ulong words = object_word_count(&objects[i]);
        if (words > HALF_MASK || (i < last_indexed && member_off > HALF_MASK))
            return -1;
        member_off += 1ULL + words;
    }
    if (dobj_write_word(out, sixbit_word(DARC_MAGIC_TEXT)) != 0 ||
        dobj_write_word(out, dobj_word_halves(count, index_count)) != 0)
        return -1;
    member_base = 2ULL + index_words;
    member_off = member_base;
    for (i = 0ULL; i < count; i++) {
        for (j = 0ULL; j < objects[i].symbol_count; j++) {
            p10_ulong len;
            if (!DOBJ_SYMBOL_DEFINED(objects[i].symbols[j].kind))
                continue;
            len = (p10_ulong)strlen(objects[i].symbols[j].name);
            h = dobj_word_halves(member_off, len);
            if (dobj_write_word(out, h) != 0 ||
                write_name(out, objects[i].symbols[j].name) != 0)
                return -1;
        }
        member_off += 1ULL + object_word_count(&objects[i]);
    }
    for (i = 0ULL; i < count; i++) {
        h = dobj_word_halves(0ULL, object_word_count(&objects[i]));
        if (dobj_write_word(out, h) != 0 || dobj_write(out, &objects[i]) != 0)
            return -1;
    }
    return 0;
}

int dobj_archive_open(FILE *f, struct dobj_archive *ar)
{
    struct dobj_word h0, h1;
    p10_ulong i;
    p10_ulong off, end;
    p10_long pos;

    memset(ar, 0, sizeof(*ar));
    if (fseek(f, 0LL, SEEK_SET) != 0 || dobj_read_word(f, &h0) != 0 ||
        dobj_read_word(f, &h1) != 0 ||
        !word_equal(h0, sixbit_word(DARC_MAGIC_TEXT)))
        return -1;
    ar->file = f;
    ar->index_count = h1.rh;
    ar->member_count = h1.lh;
    ar->index = (struct dobj_archive_index *)xarray(ar->index_count, sizeof(*ar->index));
    if (ar->index_count && !ar->index)
        return -1;
    for (i = 0ULL; i < ar->index_count; i++) {
        struct dobj_word ih;
        p10_ulong len;
        if (dobj_read_word(f, &ih) != 0) goto bad;
        ar->index[i].member_offset = ih.lh;
        len = ih.rh;
        if (len == 0ULL || read_name(f, ar->index[i].name, len) != 0)
            goto bad;
    }
    pos = ftell(f);
    if (pos < 0LL || pos % 8LL != 0LL || fseek(f, 0LL, SEEK_END) != 0)
        goto bad;
    ar->member_base = (p10_ulong)(pos / 8LL);
    pos = ftell(f);
    if (pos < 0LL || pos % 8LL != 0LL)
        goto bad;
    end = (p10_ulong)(pos / 8LL);
    off = ar->member_base;
    /* The member headers, not index pointers, define the framing. */
    for (i = 0ULL; i < ar->member_count; ++i) {
        struct dobj_word mh;
        if (off >= end || fseek(f, (p10_long)(off * 8ULL), SEEK_SET) != 0 ||
            dobj_read_word(f, &mh) != 0 || mh.lh != 0ULL ||
            mh.rh < 5ULL || mh.rh > end - off - 1ULL)
            goto bad;
        off += 1ULL + mh.rh;
    }
    if (off != end || (ar->member_count == 0ULL && ar->index_count != 0ULL))
        goto bad;
    return 0;
bad:
    dobj_archive_close(ar);
    return -1;
}

void dobj_archive_close(struct dobj_archive *ar)
{
    free(ar->index);
    ar->index = NULL;
    ar->index_count = 0ULL;
    ar->file = NULL;
}

int dobj_archive_find(const struct dobj_archive *ar, const char *name,
                      p10_ulong *member_offset)
{
    p10_ulong i;
    for (i = 0ULL; i < ar->index_count; i++) {
        if (strcmp(ar->index[i].name, name) == 0) {
            *member_offset = ar->index[i].member_offset;
            return 1;
        }
    }
    return 0;
}

int dobj_archive_read_member(const struct dobj_archive *ar,
                             p10_ulong member_offset,
                             struct dobj_object *obj)
{
    struct dobj_word mh;
    p10_ulong i, off;
    p10_long pos;
    /* Only a real member boundary may be selected by the index. */
    off = ar->member_base;
    for (i = 0ULL; i < ar->member_count && off <= member_offset; ++i) {
        if (fseek(ar->file, (p10_long)(off * 8ULL), SEEK_SET) != 0 ||
            dobj_read_word(ar->file, &mh) != 0 || mh.lh != 0ULL || mh.rh < 5ULL)
            return -1;
        if (off == member_offset) {
            if (dobj_read(ar->file, obj) != 0)
                return -1;
            pos = ftell(ar->file);
            if (pos < 0LL || (p10_ulong)pos != (off + 1ULL + mh.rh) * 8ULL) {
                dobj_free(obj);
                return -1;
            }
            return 0;
        }
        off += 1ULL + mh.rh;
    }
    return -1;
}
