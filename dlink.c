#include "dobj.h"
#include "p10stack-policy.inc"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <ctype.h>
#include "p10-host.h"

#define HALF_MASK 0777777ULL
#define DXR_BSS_MASK 0077777ULL
#define DXR_F_COMPRESSED 0100000ULL
#define DXR_F_PURE   0200000ULL
#define DXR_F_RT_REQUIRED 0400000ULL
#define XIP_MAGIC_LH 054506ULL
#define XIP_HEADER_WORDS 020ULL
#define XIP_FILE_WORDS 04000ULL
#define XIP_EXIT_OPCODE 040ULL
#define XIP_MOVEI_OPCODE 0201ULL

#define PURITY_UNKNOWN 0
#define PURITY_PURE    1
struct link_object {
    struct dobj_object obj;
    char *source_name;
    p10_ulong text_base;
    p10_ulong data_base;
    p10_ulong bss_base;
    p10_ulong kept_text_words;
    p10_ulong *text_map;
    unsigned char *text_keep;
    int gc_state; /* 0 unmarked, 1 queued, 2 scanned */
    unsigned char *gc_regions; /* One live byte per explicit TEXT region. */
};

struct fold_rule {
    int donor_object;
    p10_ulong donor_off;
    int anchor_object;
    p10_ulong anchor_off;
    p10_ulong words;
};

struct link_archive {
    FILE *file;
    struct dobj_archive ar;
    p10_ulong *loaded_offsets;
    int loaded_count;
    int loaded_cap;
};

struct global_def {
    char name[DOBJ_NAME_MAX + 1];
    int object_index;
    p10_ulong symbol_index;
};

struct linker {
    int integer_abi;
    p10_ulong image_base;
    int extended;
    p10_ulong extended_bases[4];
    struct link_object *objects;
    int object_count;
    int object_cap;
    struct link_archive *archives;
    int archive_count;
    int archive_cap;
    struct global_def *defs;
    int def_count;
    int def_cap;
    int daimos_uuo_relax;
    struct fold_rule *folds;
    int fold_count;
    int fold_cap;
};


static int opcode_writes_ea(p10_ulong op)
{
    if (op == 0136ULL || op == 0202ULL || op == 0203ULL ||
        op == 0206ULL || op == 0207ULL || op == 0212ULL ||
        op == 0213ULL || op == 0216ULL || op == 0217ULL ||
        op == 0222ULL || op == 0223ULL || op == 0226ULL ||
        op == 0227ULL || op == 0232ULL || op == 0233ULL ||
        op == 0236ULL || op == 0237ULL || op == 0250ULL ||
        op == 0262ULL || op == 0264ULL || op == 0266ULL ||
        op == 0272ULL || op == 0273ULL || op == 0276ULL ||
        op == 0277ULL)
        return 1;
    if (op >= 0350ULL && op <= 0357ULL)
        return 1;
    if (op >= 0370ULL && op <= 0377ULL)
        return 1;
    if (op >= 0400ULL && op <= 0477ULL && (op & 3ULL) >= 2ULL)
        return 1;
    if (op >= 0500ULL && op <= 0577ULL && (op & 3ULL) >= 2ULL)
        return 1;
    return 0;
}

/*
 * Prove only the easy case: an unindexed, non-indirect writing operand
 * whose effective address is inside the *relocated* TEXT range.
 *
 * v1614: EA is an absolute 18-bit machine address, while image[] is
 * indexed relative to the link base. Comparing EA with text_words alone
 * wrongly rejects writes to AC0..AC17, e.g. POP 17,10, for a DXR linked
 * at 020, and misses writes to the last image-base words of real TEXT.
 * Machine addresses 0..017 always select the PDP-10 accumulators, not
 * user TEXT, including when the link base itself is zero.
 *
 * Failure to find a direct store is deliberately not a general proof of
 * purity: computed/indirect stores and block/byte operations may write.
 */
static int definite_text_write(const struct dobj_word *image,
                               const struct dobj_word *relmap,
                               p10_ulong image_base,
                               p10_ulong text_words,
                               p10_ulong *where)
{
    p10_ulong i;
    for (i = 0ULL; i < text_words; i++) {
        p10_ulong op, indirect, index, ea;
        op = (image[i].lh >> 9) & 0777ULL;
        indirect = (image[i].lh >> 4) & 1ULL;
        index = image[i].lh & 017ULL;
        ea = image[i].rh & HALF_MASK;
        if (!indirect && index == 0ULL && opcode_writes_ea(op)) {
            p10_ulong bit = i % 36ULL;
            const struct dobj_word *m = &relmap[i / 36ULL];
            int relative = bit < 18ULL ?
                (m->lh & (1ULL << (17ULL - bit))) != 0ULL :
                (m->rh & (1ULL << (35ULL - bit))) != 0ULL;
            /* A marked RH is an image offset, not an AC address.
             * The loader moves it with the image, including low offsets. */
            if (relative ? ea >= text_words :
                (ea < 020ULL || ea < image_base ||
                 ea - image_base >= text_words))
                continue;
            if (where != NULL)
                *where = i;
            return 1;
        }
    }
    return 0;
}

static void *grow_array(void *p, int *cap, size_t elem_size)
{
    int newcap;
    void *q;

    if (*cap > INT_MAX / 2)
        return NULL;
    newcap = *cap == 0 ? 8 : *cap * 2;
    if ((size_t)newcap > ((size_t)-1) / elem_size)
        return NULL;
    q = realloc(p, (size_t)newcap * elem_size);
    if (q == NULL)
        return NULL;
    *cap = newcap;
    return q;
}

static char *dup_string(const char *s)
{
    size_t n;
    char *p;
    if (s == NULL)
        return NULL;
    n = strlen(s) + 1U;
    p = (char *)malloc(n);
    if (p != NULL)
        memcpy(p, s, n);
    return p;
}

static struct dobj_word sixbit_word(const char *s)
{
    struct dobj_word w;
    p10_ulong v[6];
    int i;
    for (i = 0; i < 6; i++) {
        unsigned int ch;
        ch = (unsigned int)(unsigned char)s[i];
        if (ch < 040U || ch > 0137U) ch = 040U;
        v[i] = (p10_ulong)(ch - 040U) & 077ULL;
    }
    w.lh = (v[0] << 12) | (v[1] << 6) | v[2];
    w.rh = (v[3] << 12) | (v[4] << 6) | v[5];
    return w;
}

static int add_object(struct linker *l, struct dobj_object *obj,
                      const char *source_name)
{
    /* Check every selected root and archive member before relocation. */
    if (obj->integer_abi != DOBJ_ABI_UNSPECIFIED) {
        if (l->integer_abi != DOBJ_ABI_UNSPECIFIED &&
            l->integer_abi != obj->integer_abi) {
            fprintf(stderr, "dlink: integer ABI mismatch: expected %d, got %d (%s)\n",
                    l->integer_abi, obj->integer_abi,
                    source_name != NULL ? source_name : "archive member");
            return -1;
        }
        l->integer_abi = obj->integer_abi;
    }
    if (!l->extended && obj->format == DOBJ_FORMAT_ADDR30) {
        fprintf(stderr, "dlink: DOBJ2 requires --extended\n");
        return -1;
    }
    if (l->extended && obj->format == DOBJ_FORMAT_WORD36) {
        fprintf(stderr, "dlink: DOBJ3 not supported in P10X1 links\n");
        return -1;
    }
    if (l->object_count == l->object_cap) {
        void *p;
        p = grow_array(l->objects, &l->object_cap, sizeof(l->objects[0]));
        if (p == NULL)
            return -1;
        l->objects = (struct link_object *)p;
    }
    memset(&l->objects[l->object_count], 0,
           sizeof(l->objects[l->object_count]));
    l->objects[l->object_count].obj = *obj;
    l->objects[l->object_count].kept_text_words = obj->text_words;
    l->objects[l->object_count].source_name = dup_string(source_name);
    if (source_name != NULL &&
        l->objects[l->object_count].source_name == NULL)
        return -1;
    memset(obj, 0, sizeof(*obj));
    l->object_count++;
    return 0;
}

static int find_object_by_name(const struct linker *l, const char *name)
{
    int i;
    for (i = 0; i < l->object_count; i++)
        if (l->objects[i].source_name != NULL &&
            strcmp(l->objects[i].source_name, name) == 0)
            return i;
    return -1;
}

static const struct dobj_reloc *
fold_half_reloc(const struct dobj_object *o, p10_ulong off, int left)
{
    p10_ulong i;

    for (i = 0ULL; i < o->reloc_count; i++) {
        const struct dobj_reloc *r = &o->relocs[i];
        int match;

        if (r->loc_sec != DOBJ_SEC_TEXT || r->offset != off)
            continue;
        if (left)
            match = r->type == DOBJ_RELOC_LOCAL_LH18 ||
                    r->type == DOBJ_RELOC_SYMBOL_LH18;
        else
            match = r->type == DOBJ_RELOC_LOCAL_RH18 ||
                    r->type == DOBJ_RELOC_SYMBOL_RH18;
        if (match)
            return r;
    }
    return NULL;
}

static int
fold_half_equal(const struct dobj_object *a, p10_ulong ao,
                const struct dobj_object *b, p10_ulong bo,
                p10_ulong abase, p10_ulong bbase,
                p10_ulong span, int left)
{
    const struct dobj_reloc *ar = fold_half_reloc(a, ao, left);
    const struct dobj_reloc *br = fold_half_reloc(b, bo, left);
    p10_ulong aw = left ? a->text[ao].lh : a->text[ao].rh;
    p10_ulong bw = left ? b->text[bo].lh : b->text[bo].rh;

    if (ar == NULL || br == NULL)
        return ar == br && aw == bw;
    if (ar->type != br->type)
        return 0;
    if (ar->type == DOBJ_RELOC_SYMBOL_RH18 ||
        ar->type == DOBJ_RELOC_SYMBOL_LH18) {
        const struct dobj_symbol *as;
        const struct dobj_symbol *bs;

        if (ar->symbol == 0ULL || ar->symbol > a->symbol_count ||
            br->symbol == 0ULL || br->symbol > b->symbol_count)
            return 0;
        as = &a->symbols[ar->symbol - 1ULL];
        bs = &b->symbols[br->symbol - 1ULL];
        return strcmp(as->name, bs->name) == 0 &&
               ar->addend.lh == br->addend.lh &&
               ar->addend.rh == br->addend.rh;
    }
    if (ar->target_sec != br->target_sec)
        return 0;
    if (ar->target_sec == DOBJ_SEC_TEXT) {
        int ain = ar->addend.rh >= abase && ar->addend.rh < abase + span;
        int bin = br->addend.rh >= bbase && br->addend.rh < bbase + span;
        if (ain != bin)
            return 0;
        if (ain)
            return ar->addend.rh - abase == br->addend.rh - bbase &&
                   ar->addend.lh == br->addend.lh;
    }
    /* Numeric local offsets in distinct objects are not identical
     * addresses after linking.  Only absolute constants or relocations
     * wholly within the matched TEXT ranges can be shared safely. */
    if (a != b && ar->target_sec != DOBJ_SEC_ABS)
        return 0;
    return ar->addend.lh == br->addend.lh &&
           ar->addend.rh == br->addend.rh;
}

static int
fold_range_equal(const struct dobj_object *a, p10_ulong abase,
                 const struct dobj_object *b, p10_ulong bbase,
                 p10_ulong words)
{
    p10_ulong i;

    for (i = 0ULL; i < words; i++)
        if (!fold_half_equal(a, abase + i, b, bbase + i,
                             abase, bbase, words, 0) ||
            !fold_half_equal(a, abase + i, b, bbase + i,
                             abase, bbase, words, 1))
            return 0;
    return 1;
}

static int add_fold_rule(struct linker *l, int donor_object,
                         p10_ulong donor_off, int anchor_object,
                         p10_ulong anchor_off, p10_ulong words)
{
    struct fold_rule *r;
    if (words == 0ULL)
        return -1;
    if (l->fold_count == l->fold_cap) {
        void *p = grow_array(l->folds, &l->fold_cap, sizeof(l->folds[0]));
        if (p == NULL)
            return -1;
        l->folds = (struct fold_rule *)p;
    }
    r = &l->folds[l->fold_count++];
    r->donor_object = donor_object;
    r->donor_off = donor_off;
    r->anchor_object = anchor_object;
    r->anchor_off = anchor_off;
    r->words = words;
    return 0;
}

static int load_fold_plan(struct linker *l, const char *name)
{
    FILE *f;
    char line[4096];
    int first_line = 1;

    f = fopen(name, "r");
    if (f == NULL) {
        perror(name);
        return -1;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        char *kind, *dn, *doff, *an, *aoff, *words, *save;
        p10_ulong dv, av, wv;
        char *end;
        int di, ai;

        line[strcspn(line, "\r\n")] = '\0';
        if (first_line) {
            first_line = 0;
            if (strcmp(line, "P10FOLD1") != 0) {
                fprintf(stderr, "dlink: bad fold plan header\n");
                fclose(f);
                return -1;
            }
            continue;
        }
        if (line[0] == '\0')
            continue;
        /* Split exactly six tab-separated fields without strtok's state. */
        {
            char *fields[6];
            char *p = line;
            unsigned i;

            for (i = 0; i < 6; ++i) {
                char *tab;

                fields[i] = p;
                tab = strchr(p, '\t');
                if (i == 5) {
                    if (tab != NULL)
                        break;
                } else {
                    if (tab == NULL)
                        break;
                    *tab = '\0';
                    p = tab + 1;
                }
            }
            kind = i == 6 ? fields[0] : NULL;
            dn = i == 6 ? fields[1] : NULL;
            doff = i == 6 ? fields[2] : NULL;
            an = i == 6 ? fields[3] : NULL;
            aoff = i == 6 ? fields[4] : NULL;
            words = i == 6 ? fields[5] : NULL;
            save = NULL;
        }
        if (kind == NULL || strcmp(kind, "FOLD") != 0 || dn == NULL ||
            doff == NULL || an == NULL || aoff == NULL || words == NULL ||
            *dn == '\0' || *doff == '\0' || *an == '\0' ||
            *aoff == '\0' || *words == '\0' || save != NULL) {
            fprintf(stderr, "dlink: malformed fold plan line\n");
            fclose(f);
            return -1;
        }
        dv = strtoull(doff, &end, 8);
        if (*doff == '\0' || *end != '\0') {
            fclose(f);
            return -1;
        }
        av = strtoull(aoff, &end, 8);
        if (*aoff == '\0' || *end != '\0') {
            fclose(f);
            return -1;
        }
        wv = strtoull(words, &end, 8);
        if (*words == '\0' || *end != '\0' || wv == 0ULL) {
            fclose(f);
            return -1;
        }
        di = find_object_by_name(l, dn);
        ai = find_object_by_name(l, an);
        if (di < 0 || ai < 0) {
            fprintf(stderr, "dlink: fold plan object not found: %s / %s\n",
                    dn, an);
            fclose(f);
            return -1;
        }
        if (dv + wv > l->objects[di].obj.text_words ||
            av + wv > l->objects[ai].obj.text_words) {
            fprintf(stderr, "dlink: fold range outside object TEXT\n");
            fclose(f);
            return -1;
        }
        if (!fold_range_equal(&l->objects[di].obj, dv,
                              &l->objects[ai].obj, av, wv)) {
            fprintf(stderr, "dlink: stale or invalid fold plan range: "
                    "%s+%06llo / %s+%06llo\n", dn, dv, an, av);
            fclose(f);
            return -1;
        }
        if (add_fold_rule(l, di, dv, ai, av, wv) != 0) {
            fclose(f);
            return -1;
        }
    }
    if (ferror(f) || first_line) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static int prepare_text_maps(struct linker *l)
{
    int oi, fi;
    for (oi = 0; oi < l->object_count; oi++) {
        struct link_object *o = &l->objects[oi];
        if (o->obj.text_words == 0ULL ||
            (!o->text_keep && !l->fold_count))
            continue;
        if (!o->text_keep) {
            o->text_keep = (unsigned char *)malloc((size_t)o->obj.text_words);
            if (!o->text_keep)
                return -1;
            memset(o->text_keep, 1, (size_t)o->obj.text_words);
        }
        o->text_map = (p10_ulong *)malloc(
            (size_t)(o->obj.text_words + 1ULL) * sizeof(*o->text_map));
        if (o->text_keep == NULL || o->text_map == NULL)
            return -1;
    }
    for (fi = 0; fi < l->fold_count; fi++) {
        struct fold_rule *r = &l->folds[fi];
        struct link_object *d = &l->objects[r->donor_object];
        p10_ulong i;
        for (i = 0ULL; i < r->words; i++) {
            if (!d->text_keep[r->donor_off + i]) {
                fprintf(stderr, "dlink: overlapping fold donors\n");
                return -1;
            }
            d->text_keep[r->donor_off + i] = 0;
        }
    }
    for (fi = 0; fi < l->fold_count; fi++) {
        struct fold_rule *r = &l->folds[fi];
        struct link_object *a = &l->objects[r->anchor_object];
        p10_ulong i;
        for (i = 0ULL; i < r->words; i++)
            if (!a->text_keep[r->anchor_off + i]) {
                fprintf(stderr, "dlink: fold anchor is also removed\n");
                return -1;
            }
    }
    for (oi = 0; oi < l->object_count; oi++) {
        struct link_object *o = &l->objects[oi];
        p10_ulong i, kept = 0ULL;
        if (o->obj.text_words == 0ULL) {
            o->kept_text_words = 0ULL;
            continue;
        }
        if (!o->text_keep)
            continue;
        for (i = 0ULL; i < o->obj.text_words; i++) {
            o->text_map[i] = kept;
            if (o->text_keep[i])
                kept++;
        }
        o->text_map[o->obj.text_words] = kept;
        o->kept_text_words = kept;
    }
    return 0;
}

static int find_def(const struct linker *l, const char *name)
{
    int i;
    for (i = 0; i < l->def_count; i++)
        if (strcmp(l->defs[i].name, name) == 0)
            return i;
    return -1;
}

static int rebuild_defs(struct linker *l)
{
    int oi;
    l->def_count = 0;
    for (oi = 0; oi < l->object_count; oi++) {
        struct dobj_object *o;
        p10_ulong si;
        o = &l->objects[oi].obj;
        for (si = 0ULL; si < o->symbol_count; si++) {
            struct dobj_symbol *s;
            s = &o->symbols[si];
            int di;
            if (!DOBJ_SYMBOL_DEFINED(s->kind))
                continue;
            di = find_def(l, s->name);
            if (di >= 0) {
                struct global_def *d = &l->defs[di];
                const struct dobj_symbol *old =
                    &l->objects[d->object_index].obj.symbols[d->symbol_index];
                if (s->kind == DOBJ_SYM_WEAK_DEF)
                    continue; /* First weak definition wins unless strong. */
                if (old->kind == DOBJ_SYM_WEAK_DEF) {
                    d->object_index = oi;
                    d->symbol_index = si;
                    continue;
                }
                fprintf(stderr, "dlink: duplicate global: %s\n", s->name);
                return -1;
            }
            if (l->def_count == l->def_cap) {
                void *p;
                p = grow_array(l->defs, &l->def_cap, sizeof(l->defs[0]));
                if (p == NULL) {
                    fprintf(stderr, "dlink: out of memory for globals\n");
                    return -1;
                }
                l->defs = (struct global_def *)p;
            }
            memcpy(l->defs[l->def_count].name, s->name,
                   strlen(s->name) + 1U);
            l->defs[l->def_count].object_index = oi;
            l->defs[l->def_count].symbol_index = si;
            l->def_count++;
        }
    }
    return 0;
}

static int archive_offset_loaded(const struct link_archive *a,
                                 p10_ulong off)
{
    int i;
    for (i = 0; i < a->loaded_count; i++)
        if (a->loaded_offsets[i] == off)
            return 1;
    return 0;
}

static int try_extract(struct linker *l, const char *name)
{
    int ai;
    for (ai = 0; ai < l->archive_count; ai++) {
        p10_ulong off, si;
        struct dobj_object obj;
        if (!dobj_archive_find(&l->archives[ai].ar, name, &off))
            continue;
        if (archive_offset_loaded(&l->archives[ai], off))
            return -1; /* Requested definition is absent from loaded member. */
        if (l->archives[ai].loaded_count == l->archives[ai].loaded_cap) {
            void *p;
            p = grow_array(l->archives[ai].loaded_offsets,
                           &l->archives[ai].loaded_cap,
                           sizeof(l->archives[ai].loaded_offsets[0]));
            if (p == NULL)
                return -1;
            l->archives[ai].loaded_offsets = (p10_ulong *)p;
        }
        if (dobj_archive_read_member(&l->archives[ai].ar, off, &obj) != 0) {
            fprintf(stderr, "dlink: bad archive member for %s\n", name);
            return -1;
        }
        /* A selected index entry must name a definition in that
         * member, not merely an object that happens to resolve another
         * import. Keep archive extraction lazy. */
        for (si = 0ULL; si < obj.symbol_count; ++si)
            if (DOBJ_SYMBOL_DEFINED(obj.symbols[si].kind) &&
                strcmp(obj.symbols[si].name, name) == 0)
                break;
        if (si == obj.symbol_count) {
            fprintf(stderr, "dlink: archive index has no definition for %s\n", name);
            dobj_free(&obj);
            return -1;
        }
        if (add_object(l, &obj, NULL) != 0) {
            fprintf(stderr, "dlink: archive member for %s rejected\n", name);
            dobj_free(&obj);
            return -1;
        }
        l->archives[ai].loaded_offsets[l->archives[ai].loaded_count++] = off;
        return 1;
    }
    return 0;
}


struct daimos_uuo_veneer {
    const char *name;
    p10_ulong opcode;
    p10_ulong index;
};

/*
 * Only veneers whose complete implementation is exactly one monitor UUO
 * followed by POPJ are listed here.  Helpers which alter arguments before
 * trapping (for example mkdir, dtfs_check and write_nonets) are intentionally
 * absent: relaxing those would change the C ABI semantics.
 */
static const struct daimos_uuo_veneer daimos_uuo_veneers[] = {
    { "dsys_exit",        0040ULL, 1ULL },
    { "dsys_open",        0041ULL, 1ULL },
    { "dsys_close",       0042ULL, 1ULL },
    { "dsys_chdir",       0045ULL, 1ULL },
    { "dsys_getcwd",      0046ULL, 1ULL },
    { "dsys_stat",        0047ULL, 1ULL },
    { "dsys_dirread",     0050ULL, 1ULL },
    { "dsys_unlink",      0052ULL, 1ULL },
    { "dsys_rename",      0053ULL, 1ULL },
    { "dsys_truncate",    0054ULL, 1ULL },
    { "dsys_read_words",  0055ULL, 1ULL },
    { "dsys_write_words", 0056ULL, 1ULL },
    { "dsys_procinfo",    0057ULL, 1ULL },
    { "dsys_meminfo",     0060ULL, 1ULL },
    { "dsys_readchar",    0061ULL, 1ULL },
    { "dsys_writechar",   0062ULL, 1ULL },
    { "dsys_halt",        0063ULL, 0ULL },
    { "dsys_chmod",       0064ULL, 1ULL },
    { "dsys_dtfs_mount",  0066ULL, 1ULL },
    { "dsys_unmount",     0067ULL, 1ULL },
    { "dsys_flock",       0070ULL, 1ULL },
    { "dsys_dup",         0071ULL, 1ULL },
    { "dsys_symlink",     0072ULL, 1ULL },
    { "dsys_nice",        0073ULL, 1ULL },
    { "dsys_run",         0074ULL, 1ULL },
    { "dsys_wait",        0075ULL, 1ULL },
    { "dsys_getpid",      0076ULL, 0ULL },
    { "dsys_procctl",     0077ULL, 1ULL }
};

static const struct daimos_uuo_veneer *daimos_uuo_veneer(const char *name)
{
    size_t i;
    for (i = 0U; i < sizeof(daimos_uuo_veneers) / sizeof(daimos_uuo_veneers[0]); i++)
        if (strcmp(name, daimos_uuo_veneers[i].name) == 0)
            return &daimos_uuo_veneers[i];
    return NULL;
}

static int direct_pushj17_reloc(const struct dobj_object *o,
                                const struct dobj_reloc *r,
                                const char *name)
{
    const struct dobj_symbol *u;
    p10_ulong lh;
    p10_ulong i;
    p10_long add;

    if (r->loc_sec != DOBJ_SEC_TEXT || r->type != DOBJ_RELOC_SYMBOL_RH18 ||
        r->offset >= o->text_words || r->symbol == 0ULL ||
        r->symbol > o->symbol_count)
        return 0;
    u = &o->symbols[r->symbol - 1ULL];
    if (u->kind != DOBJ_SYM_UNDEF || strcmp(u->name, name) != 0)
        return 0;
    if (dobj_word_addend18(r->addend, &add) != 0 || add != 0LL)
        return 0;
    lh = o->text[r->offset].lh & HALF_MASK;
    if (((lh >> 9) & 0777ULL) != 0260ULL ||
        ((lh >> 5) & 017ULL) != 017ULL ||
        ((lh >> 4) & 1ULL) != 0ULL || (lh & 017ULL) != 0ULL ||
        o->text[r->offset].rh != 0ULL)
        return 0;
    /* Replacing a complete instruction must not discard another
     * relocation at the same site, regardless of record order. */
    for (i = 0ULL; i < o->reloc_count; ++i)
        if (&o->relocs[i] != r &&
            o->relocs[i].loc_sec == DOBJ_SEC_TEXT &&
            o->relocs[i].offset == r->offset)
            return 0;
    return 1;
}

/* An undefined declaration requires a provider only when a relocation
 * consumes that symbol.  DOBJ symbol indices are one-based in relocations.
 * Reuse the object records instead of allocating a persistent use index.
 */
static int symbol_has_relocation(const struct dobj_object *o,
                                 p10_ulong index)
{
    p10_ulong ri;
    for (ri = 0ULL; ri < o->reloc_count; ri++)
        if ((o->relocs[ri].type == DOBJ_RELOC_SYMBOL_RH18 ||
             o->relocs[ri].type == DOBJ_RELOC_SYMBOL_LH18 ||
             o->relocs[ri].type == DOBJ_RELOC_SYMBOL_ADDR30 ||
             (o->relocs[ri].type == DOBJ_RELOC_WORD36 &&
              o->relocs[ri].target_sec == DOBJ_SEC_ABS)) &&
            o->relocs[ri].symbol == index + 1ULL)
            return 1;
    return 0;
}

/*
 * A missing veneer definition is safe only when every reference to that
 * symbol is an exact direct PUSHJ 17 call which this linker can replace.
 * Any address-taking, indexing, indirection or nonzero addend forces normal
 * symbol resolution and therefore preserves a callable veneer.
 */
static int symbol_fully_daimos_uuo_relaxable(struct linker *l,
                                              const char *name)
{
    int oi;
    int seen;

    if (!l->daimos_uuo_relax || daimos_uuo_veneer(name) == NULL)
        return 0;
    seen = 0;
    for (oi = 0; oi < l->object_count; oi++) {
        struct dobj_object *o;
        p10_ulong ri;
        o = &l->objects[oi].obj;
        for (ri = 0ULL; ri < o->reloc_count; ri++) {
            struct dobj_reloc *r;
            struct dobj_symbol *u;
            r = &o->relocs[ri];
            if (r->type == DOBJ_RELOC_WORD36 &&
                r->target_sec != DOBJ_SEC_ABS)
                continue;
            if (r->symbol == 0ULL || r->symbol > o->symbol_count)
                continue;
            u = &o->symbols[r->symbol - 1ULL];
            if (u->kind != DOBJ_SYM_UNDEF || strcmp(u->name, name) != 0)
                continue;
            seen = 1;
            if (!direct_pushj17_reloc(o, r, name))
                return 0;
        }
    }
    return seen;
}

static int resolve_archives(struct linker *l)
{
    int changed;
    do {
        int oi;
        changed = 0;
        if (rebuild_defs(l) != 0)
            return -1;
        for (oi = 0; oi < l->object_count; oi++) {
            struct dobj_object *o;
            p10_ulong si;
            o = &l->objects[oi].obj;
            for (si = 0ULL; si < o->symbol_count; si++) {
                int r;
                if (o->symbols[si].kind != DOBJ_SYM_UNDEF)
                    continue;
                if (!symbol_has_relocation(o, si))
                    continue;
                if (find_def(l, o->symbols[si].name) >= 0)
                    continue;
                if (symbol_fully_daimos_uuo_relaxable(l,
                                                       o->symbols[si].name))
                    continue;
                r = try_extract(l, o->symbols[si].name);
                if (r < 0)
                    return -1;
                if (r > 0) {
                    changed = 1;
                    break;
                }
            }
            if (changed)
                break;
        }
    } while (changed);
    if (rebuild_defs(l) != 0)
        return -1;
    return 0;
}

static int check_undefined(struct linker *l)
{
    int oi;
    for (oi = 0; oi < l->object_count; oi++) {
        struct dobj_object *o;
        p10_ulong si;
        o = &l->objects[oi].obj;
        for (si = 0ULL; si < o->symbol_count; si++) {
            if (o->symbols[si].kind == DOBJ_SYM_UNDEF &&
                symbol_has_relocation(o, si) &&
                find_def(l, o->symbols[si].name) < 0 &&
                !symbol_fully_daimos_uuo_relaxable(l,
                                                    o->symbols[si].name)) {
                fprintf(stderr, "dlink: undefined symbol: %s\n",
                        o->symbols[si].name);
                return -1;
            }
        }
    }
    return 0;
}

#include "dlink-strip.inc"

static int layout(struct linker *l, p10_ulong *text_words,
                  p10_ulong *data_words, p10_ulong *bss_words)
{
    p10_ulong t, d, b;
    int i;
    t = d = b = 0ULL;
    for (i = 0; i < l->object_count; i++) {
        l->objects[i].text_base = t;
        t += l->objects[i].kept_text_words;
    }
    for (i = 0; i < l->object_count; i++) {
        l->objects[i].data_base = t + d;
        d += l->objects[i].obj.data_words;
    }
    for (i = 0; i < l->object_count; i++) {
        l->objects[i].bss_base = t + d + b;
        b += l->objects[i].obj.bss_words;
    }
    if (t > HALF_MASK || d > HALF_MASK || b > HALF_MASK ||
        t + d > HALF_MASK || t + d + b > HALF_MASK) {
        fprintf(stderr, "dlink: image exceeds 18-bit address space\n");
        return -1;
    }
    *text_words = t;
    *data_words = d;
    *bss_words = b;
    return 0;
}

static int mapped_text_offset(struct linker *l, int oi, p10_ulong off,
                              int *mapped_object, p10_ulong *mapped_off)
{
    int fi;
    struct link_object *o;
    if (oi < 0 || oi >= l->object_count)
        return -1;
    o = &l->objects[oi];
    if (off > o->obj.text_words)
        return -1;
    if (off == o->obj.text_words) {
        *mapped_object = oi;
        *mapped_off = off;
        return 0;
    }
    for (fi = 0; fi < l->fold_count; fi++) {
        const struct fold_rule *r = &l->folds[fi];
        if (r->donor_object == oi && off >= r->donor_off &&
            off < r->donor_off + r->words) {
            *mapped_object = r->anchor_object;
            *mapped_off = r->anchor_off + (off - r->donor_off);
            return 0;
        }
    }
    *mapped_object = oi;
    *mapped_off = off;
    return 0;
}

static int text_address(struct linker *l, int oi, p10_ulong off,
                        p10_ulong *addr)
{
    int mo;
    p10_ulong mapped;
    if (mapped_text_offset(l, oi, off, &mo, &mapped) != 0)
        return -1;
    if (mapped < l->objects[mo].obj.text_words &&
        l->objects[mo].text_keep && !l->objects[mo].text_keep[mapped])
        return -1;
    if (l->objects[mo].text_map != NULL)
        mapped = l->objects[mo].text_map[mapped];
    *addr = l->image_base + l->objects[mo].text_base + mapped;
    return *addr <= (l->extended ? DOBJ_ADDR30_MASK : HALF_MASK) ? 0 : -1;
}

static p10_ulong section_offset(const struct link_object *o, int sec)
{
    if (sec == DOBJ_SEC_TEXT) return o->text_base;
    if (sec == DOBJ_SEC_DATA) return o->data_base;
    if (sec == DOBJ_SEC_BSS) return o->bss_base;
    return 0ULL;
}

static p10_ulong section_base(const struct linker *l,
                                  const struct link_object *o, int sec)
{
    return l->image_base + section_offset(o, sec);
}

/* Absolute symbol values are words, not necessarily addresses.
 * Address consumers retain their own 18/30-bit range validation. */
static const struct dobj_symbol *definition_symbol(const struct linker *l,
                                                    int def_index)
{
    const struct global_def *d = &l->defs[def_index];
    return &l->objects[d->object_index].obj.symbols[d->symbol_index];
}

static int symbol_address(struct linker *l, int def_index,
                          p10_ulong *addr, int *relative)
{
    struct global_def *d;
    struct link_object *o;
    struct dobj_symbol *s;
    d = &l->defs[def_index];
    o = &l->objects[d->object_index];
    s = &o->obj.symbols[d->symbol_index];
    if (s->sec == DOBJ_SEC_ABS) {
        if (s->value.lh > (l->extended ? 07777ULL : 0ULL) ||
            s->value.rh > HALF_MASK)
            return -1;
        *addr = (s->value.lh << 18) | s->value.rh;
        *relative = 0;
        return 0;
    }
    if (s->sec < DOBJ_SEC_TEXT || s->sec > DOBJ_SEC_BSS ||
        s->value.lh != 0ULL)
        return -1;
    if (s->sec == DOBJ_SEC_TEXT) {
        if (text_address(l, d->object_index, s->value.rh, addr) != 0)
            return -1;
    } else {
        *addr = section_base(l, o, s->sec) + s->value.rh;
    }
    *relative = 1;
    return *addr <= (l->extended ? DOBJ_ADDR30_MASK : HALF_MASK) ? 0 : -1;
}

static void set_reloc_bit(struct dobj_word *map, p10_ulong off)
{
    p10_ulong wi;
    p10_ulong bit;
    wi = off / 36ULL;
    bit = off % 36ULL;
    if (bit < 18ULL)
        map[wi].lh |= 1ULL << (17ULL - bit);
    else
        map[wi].rh |= 1ULL << (35ULL - bit);
}


static void set_mres_reloc(struct dobj_word *map, p10_ulong off,
                           p10_ulong code)
{
    p10_ulong wi;
    p10_ulong slot;
    p10_ulong shift;

    wi = off / 18ULL;
    slot = off % 18ULL;
    if (slot < 9ULL) {
        shift = 16ULL - slot * 2ULL;
        map[wi].lh |= (code & 3ULL) << shift;
    } else {
        shift = 16ULL - (slot - 9ULL) * 2ULL;
        map[wi].rh |= (code & 3ULL) << shift;
    }
}

static int apply_relocs(struct linker *l, struct dobj_word *image,
                        struct dobj_word *relmap, struct dobj_word *mresmap)
{
    int oi;
    for (oi = 0; oi < l->object_count; oi++) {
        struct link_object *lo;
        p10_ulong ri;
        lo = &l->objects[oi];
        for (ri = 0ULL; ri < lo->obj.reloc_count; ri++) {
            struct dobj_reloc *r;
            p10_ulong loc;
            p10_ulong target;
            int relative;
            p10_long add;
            r = &lo->obj.relocs[ri];
            if (r->loc_sec == DOBJ_SEC_TEXT) {
                if (r->offset >= lo->obj.text_words) return -1;
                if (lo->text_keep != NULL && !lo->text_keep[r->offset])
                    continue;
                loc = lo->text_base +
                    (lo->text_map != NULL ? lo->text_map[r->offset] :
                    r->offset);
            } else if (r->loc_sec == DOBJ_SEC_DATA) {
                if (r->offset >= lo->obj.data_words) return -1;
                loc = lo->data_base + r->offset;
            } else {
                fprintf(stderr, "dlink: relocation location is not stored section\n");
                return -1;
            }
            if (r->type == DOBJ_RELOC_WORD36) {
                struct dobj_word anchor;
                p10_ulong low;
                if (r->target_sec == DOBJ_SEC_ABS) {
                    int di = find_def(l, lo->obj.symbols[r->symbol - 1ULL].name);
                    const struct dobj_symbol *s;
                    if (di < 0) {
                        if (lo->obj.symbols[r->symbol - 1ULL].kind != DOBJ_SYM_WEAK_UNDEF)
                            return -1;
                        anchor = dobj_word_halves(0ULL, 0ULL);
                        relative = 0;
                    } else {
                    s = definition_symbol(l, di);
                    if (s->sec == DOBJ_SEC_ABS) {
                        anchor = s->value;
                        relative = 0;
                    } else {
                        if (symbol_address(l, di, &target, &relative) != 0)
                            return -1;
                        anchor = dobj_word_halves(0ULL, target);
                    }
                    }
                } else {
                    if (r->target_sec == DOBJ_SEC_TEXT) {
                        if (text_address(l, oi, r->symbol, &target) != 0)
                            return -1;
                    } else
                        target = section_base(l, lo, r->target_sec) + r->symbol;
                    relative = 1;
                    if (target > HALF_MASK)
                        return -1;
                    anchor = dobj_word_halves(0ULL, target);
                }
                /* Existing load maps cannot propagate a carry between
                 * halves. Absolute symbols need no load-time fixup. */
                if (relative && l->image_base == 0ULL) {
                    fprintf(stderr, "dlink: WORD36 needs fixed-base linking\n");
                    return -1;
                }
                low = r->addend.rh + anchor.rh;
                image[loc] = dobj_word_halves(r->addend.lh + anchor.lh +
                                             (low >> 18), low);
                continue;
            }
            if (dobj_word_addend18(r->addend, &add) != 0) {
                fprintf(stderr, "dlink: relocation addend is outside DOBJ1 RH18 range\n");
                return -1;
            }
            if (r->type == DOBJ_RELOC_LOCAL_RH18 ||
                r->type == DOBJ_RELOC_LOCAL_LH18) {
                if (r->target_sec < DOBJ_SEC_TEXT || r->target_sec > DOBJ_SEC_BSS)
                    return -1;
                if (r->target_sec == DOBJ_SEC_TEXT && add >= 0LL &&
                    (p10_ulong)add <= lo->obj.text_words) {
                    if (text_address(l, oi, (p10_ulong)add,
                        &target) != 0)
                        return -1;
                    add = 0LL;
                } else {
                    if (r->target_sec == DOBJ_SEC_TEXT &&
                        l->fold_count != 0) {
                        p10_ulong anchor;
                        p10_ulong delta;
                        /* Packed-byte pointers may legitimately address
                         * the word before the first TEXT literal (e.g.
                         * POINT 9,label-1,35). Relocate the boundary first,
                         * then apply the signed displacement. The same rule
                         * handles references just beyond the TEXT end.
                         * Neither case may wrap the 18-bit address space. */
                        if (add < 0LL) {
                            if (text_address(l, oi, 0ULL, &anchor) != 0)
                                return -1;
                            delta = (p10_ulong)(-(add + 1LL)) + 1ULL;
                            if (delta > anchor)
                                return -1;
                            target = anchor - delta;
                        } else {
                            if (text_address(l, oi, lo->obj.text_words,
                                &anchor) != 0)
                                return -1;
                            delta = (p10_ulong)add - lo->obj.text_words;
                            if (delta > HALF_MASK - anchor)
                                return -1;
                            target = anchor + delta;
                        }
                        add = 0LL;
                    } else {
                        target = section_base(l, lo, r->target_sec);
                    }
                }
                relative = l->image_base == 0ULL;
            } else if (r->type == DOBJ_RELOC_SYMBOL_RH18 ||
                       r->type == DOBJ_RELOC_SYMBOL_LH18) {
                int di;
                struct dobj_symbol *u;
                if (r->symbol == 0ULL || r->symbol > lo->obj.symbol_count)
                    return -1;
                const struct daimos_uuo_veneer *dv;
                u = &lo->obj.symbols[r->symbol - 1ULL];
                dv = l->daimos_uuo_relax ? daimos_uuo_veneer(u->name) : NULL;
                if (dv != NULL && direct_pushj17_reloc(&lo->obj, r, u->name)) {
                    image[loc].lh = ((dv->opcode & 0777ULL) << 9) |
                                    (dv->index & 017ULL);
                    image[loc].rh = 0ULL;
                    continue;
                }
                di = find_def(l, u->name);
                if (di < 0) {
                    if (u->kind != DOBJ_SYM_WEAK_UNDEF)
                        return -1;
                    if (r->target_sec == DOBJ_SEC_WEAK_PTR) {
                        image[loc] = dobj_word_halves(0ULL, 0ULL);
                        continue;
                    }
                    target = 0ULL;
                    relative = 0;
                }
                /* Fold maps describe original TEXT offsets. A named
                 * relocation with an addend must map the complete
                 * original target, just as a local relocation does. */
                else if (l->fold_count != 0 &&
                    definition_symbol(l, di)->sec == DOBJ_SEC_TEXT) {
                    const struct global_def *d = &l->defs[di];
                    const struct dobj_symbol *s = definition_symbol(l, di);
                    p10_long off = (p10_long)s->value.rh + add;
                    if (s->value.lh != 0ULL || off < 0LL ||
                        (p10_ulong)off >
                            l->objects[d->object_index].obj.text_words) {
                        fprintf(stderr,
                            "dlink: cannot fold out-of-range symbolic TEXT addend\n");
                        return -1;
                    }
                    if (text_address(l, d->object_index, (p10_ulong)off,
                                     &target) != 0)
                        return -1;
                    add = 0LL;
                    relative = 1;
                } else if (symbol_address(l, di, &target, &relative) != 0)
                    return -1;
                if (l->image_base != 0ULL && relative)
                    relative = 0;
            } else {
                fprintf(stderr, "dlink: unsupported relocation type\n");
                return -1;
            }
            /* Negative RH18 effective-address displacements wrap modulo
             * 2^18. Restore the previously validated standalone DLINK
             * rule (48fc3df); retain strict positive and LH18 bounds. */
            if (((p10_long)target + add < 0LL &&
                 !((r->type == DOBJ_RELOC_SYMBOL_RH18 ||
                    r->type == DOBJ_RELOC_LOCAL_RH18) && add < 0LL &&
                   (p10_long)target + add >= -(p10_long)HALF_MASK)) ||
                (p10_long)target + add > (p10_long)HALF_MASK) {
                fprintf(stderr,
                    "dlink: RH18 relocation overflow in %s at %06llo"
                    " (type %llu, target %06llo, addend %lld)\n",
                    lo->source_name ? lo->source_name : "archive member",
                    r->offset, (p10_ulong)r->type, target, add);
                return -1;
            }
            if (r->type == DOBJ_RELOC_LOCAL_LH18 ||
                r->type == DOBJ_RELOC_SYMBOL_LH18) {
                /* DXR's one-bit load map can relocate only the RH.
                 * Fixed-base and absolute-symbol LH relocations need
                 * no load fixup; MRES has a separate two-bit map. */
                if (relative && relmap != NULL) {
                    fprintf(stderr, "dlink: LH18 relocation needs fixed-base DXR linking\n");
                    return -1;
                }
                image[loc].lh = (p10_ulong)((p10_long)target + add) & HALF_MASK;
                if (relative && mresmap != NULL)
                    set_mres_reloc(mresmap, loc, 2ULL);
            } else {
                image[loc].rh = (p10_ulong)((p10_long)target + add) & HALF_MASK;
                if (relative) {
                    if (relmap != NULL)
                        set_reloc_bit(relmap, loc);
                    if (mresmap != NULL)
                        set_mres_reloc(mresmap, loc, 1ULL);
                }
            }
        }
    }
    return 0;
}

/* Fixed-address host-only P10X1 images.  Do not allocate virtual gaps
 * or a second image; relocate the already loaded object words in place.
 * There is no DXR load map, folding, UUO relaxation or XIP in this mode. */
static int layout_extended(struct linker *l, p10_ulong counts[4])
{
    int i, sec, other;
    for (sec = DOBJ_SEC_TEXT; sec <= DOBJ_SEC_BSS; ++sec)
        counts[sec] = 0ULL;
    for (i = 0; i < l->object_count; ++i) {
        struct link_object *o = &l->objects[i];
        o->text_base = l->extended_bases[DOBJ_SEC_TEXT] + counts[DOBJ_SEC_TEXT];
        o->data_base = l->extended_bases[DOBJ_SEC_DATA] + counts[DOBJ_SEC_DATA];
        o->bss_base = l->extended_bases[DOBJ_SEC_BSS] + counts[DOBJ_SEC_BSS];
        counts[DOBJ_SEC_TEXT] += o->obj.text_words;
        counts[DOBJ_SEC_DATA] += o->obj.data_words;
        counts[DOBJ_SEC_BSS] += o->obj.bss_words;
        for (sec = DOBJ_SEC_TEXT; sec <= DOBJ_SEC_BSS; ++sec) {
            p10_ulong base = l->extended_bases[sec];
            if (counts[sec] && (base <= HALF_MASK ||
                counts[sec] > 01000000ULL - (base & HALF_MASK))) {
                fprintf(stderr, "dlink: extended range exceeds CPU section\n");
                return -1;
            }
        }
    }
    for (sec = DOBJ_SEC_TEXT; sec <= DOBJ_SEC_BSS; ++sec)
        for (other = sec + 1; other <= DOBJ_SEC_BSS; ++other)
            if (counts[sec] && counts[other] &&
                l->extended_bases[sec] < l->extended_bases[other] + counts[other] &&
                l->extended_bases[other] < l->extended_bases[sec] + counts[sec]) {
                fprintf(stderr, "dlink: overlapping extended ranges\n");
                return -1;
            }
    return 0;
}

static int relocate_extended(struct linker *l)
{
    int oi;
    for (oi = 0; oi < l->object_count; ++oi) {
        struct link_object *o = &l->objects[oi];
        p10_ulong ri;
        for (ri = 0; ri < o->obj.reloc_count; ++ri) {
            const struct dobj_reloc *r = &o->obj.relocs[ri];
            struct dobj_word *word;
            p10_ulong loc, target, result;
            p10_long addend;
            int relative, global;
            if (r->loc_sec == DOBJ_SEC_TEXT && r->offset < o->obj.text_words)
                word = &o->obj.text[r->offset];
            else if (r->loc_sec == DOBJ_SEC_DATA && r->offset < o->obj.data_words)
                word = &o->obj.data[r->offset];
            else
                return -1;
            loc = section_offset(o, r->loc_sec) + r->offset;
            global = r->type == DOBJ_RELOC_LOCAL_ADDR30 ||
                     r->type == DOBJ_RELOC_SYMBOL_ADDR30;
            if (r->type < DOBJ_RELOC_LOCAL_RH18 ||
                r->type > DOBJ_RELOC_SYMBOL_ADDR30)
                return -1;
            if (global ? dobj_word_addend30(r->addend, &addend) != 0 :
                         dobj_word_addend18(r->addend, &addend) != 0)
                return -1;
            if (r->type & 1) {
                if (r->target_sec < DOBJ_SEC_TEXT || r->target_sec > DOBJ_SEC_BSS)
                    return -1;
                target = section_offset(o, r->target_sec);
                relative = 1;
            } else {
                int di;
                if (r->symbol == 0ULL || r->symbol > o->obj.symbol_count)
                    return -1;
                di = find_def(l, o->obj.symbols[r->symbol - 1ULL].name);
                if (di < 0) {
                    if (o->obj.symbols[r->symbol - 1ULL].kind != DOBJ_SYM_WEAK_UNDEF)
                        return -1;
                    target = 0ULL;
                    relative = 0;
                } else if (symbol_address(l, di, &target, &relative) != 0)
                    return -1;
            }
            /* Both operands fit 30 bits; check before adding, even on a
             * 32-bit host. Negative addends can borrow across sections. */
            if (target > DOBJ_ADDR30_MASK ||
                (addend < 0 && target < (p10_ulong)-addend) ||
                (addend >= 0 && (p10_ulong)addend > DOBJ_ADDR30_MASK - target)) {
                fprintf(stderr, "dlink: extended relocation overflow\n");
                return -1;
            }
            result = addend < 0 ? target - (p10_ulong)-addend :
                                  target + (p10_ulong)addend;
            if (global) {
                word->lh = (word->lh & 0770000ULL) | (result >> 18);
                word->rh = result & HALF_MASK;
            } else {
                if ((relative && (result >> 18) != (loc >> 18)) ||
                    (!relative && result > HALF_MASK)) {
                    fprintf(stderr, "dlink: cross-section 18-bit relocation\n");
                    return -1;
                }
                if (r->type <= DOBJ_RELOC_SYMBOL_RH18)
                    word->rh = result & HALF_MASK;
                else
                    word->lh = result & HALF_MASK;
            }
        }
    }
    return 0;
}

static int write_p10x(const char *name, struct linker *l)
{
    p10_ulong counts[4], entry, pos;
    int i, sec;
    FILE *f;
    if (layout_extended(l, counts) != 0 || relocate_extended(l) != 0)
        return -1;
    entry = l->extended_bases[DOBJ_SEC_TEXT];
    for (i = 0; i < l->object_count; ++i) {
        struct dobj_object *o = &l->objects[i].obj;
        int di, relative;
        if (!o->entry_symbol)
            continue;
        di = find_def(l, o->symbols[o->entry_symbol - 1ULL].name);
        if (di < 0 || symbol_address(l, di, &entry, &relative) != 0)
            return -1;
        break;
    }
    if (entry < l->extended_bases[DOBJ_SEC_TEXT] ||
        entry - l->extended_bases[DOBJ_SEC_TEXT] >= counts[DOBJ_SEC_TEXT]) {
        fprintf(stderr, "dlink: extended entry is outside TEXT\n");
        return -1;
    }
    f = fopen(name, "wb");
    if (!f)
        return -1;
    if (dobj_write_word(f, sixbit_word("P10X1 ")) != 0 ||
        dobj_write_word(f, dobj_word_halves(entry >> 18, entry)) != 0)
        goto bad;
    for (sec = DOBJ_SEC_TEXT; sec <= DOBJ_SEC_BSS; ++sec) {
        p10_ulong base = l->extended_bases[sec];
        p10_ulong count = counts[sec];
        if (dobj_write_word(f, dobj_word_halves(base >> 18, base)) != 0 ||
            dobj_write_word(f, dobj_word_halves(count >> 18, count)) != 0)
            goto bad;
    }
    for (sec = DOBJ_SEC_TEXT; sec <= DOBJ_SEC_DATA; ++sec)
        for (i = 0; i < l->object_count; ++i) {
            struct dobj_object *o = &l->objects[i].obj;
            struct dobj_word *words = sec == DOBJ_SEC_TEXT ? o->text : o->data;
            p10_ulong count = sec == DOBJ_SEC_TEXT ? o->text_words : o->data_words;
            for (pos = 0; pos < count; ++pos)
                if (dobj_write_word(f, words[pos]) != 0)
                    goto bad;
        }
    if (fclose(f) == 0)
        return 0;
    remove(name);
    return -1;
bad:
    fclose(f);
    remove(name);
    return -1;
}

static int write_map(const char *name, struct linker *l)
{
    FILE *f;
    int i;

    f = fopen(name, "w");
    if (f == NULL)
        return -1;
    for (i = 0; i < l->def_count; i++) {
        p10_ulong addr;
        int relative;

        const struct dobj_symbol *s = definition_symbol(l, i);

        /* The map lists definitions, including full-word constants.
         * Keep the existing address formatting for narrow values. */
        if (!l->extended && s->sec == DOBJ_SEC_ABS && s->value.lh != 0ULL) {
            if (fprintf(f, "%-32s %06llo%06llo\n", l->defs[i].name,
                        s->value.lh, s->value.rh) >= 0)
                continue;
        } else if (symbol_address(l, i, &addr, &relative) == 0 &&
                   fprintf(f, "%-32s %06llo\n", l->defs[i].name, addr) >= 0)
            continue;
        fclose(f);
        remove(name);
        return -1;
    }
    if (fclose(f) != 0) {
        remove(name);
        return -1;
    }
    return 0;
}

/* Restricted first-generation XIP programs cannot write user memory:
 * unindexed, non-indirect MOVEI is the only instruction before the final
 * SYS_EXIT monitor UUO. No other calls or computed memory operands can be
 * mistaken for a proof of read-only behavior. This is intentionally much
 * stronger than the ordinary DXR --pure text-write heuristic. */
static int xip_instructions_safe(const struct dobj_word *image,
                                  p10_ulong words)
{
    p10_ulong i;
    if (words == 0ULL)
        return 0;
    for (i = 0ULL; i < words; i++) {
        p10_ulong op = (image[i].lh >> 9) & 0777ULL;
        p10_ulong indirect = (image[i].lh >> 4) & 1ULL;
        p10_ulong index = image[i].lh & 017ULL;
        if (i == words - 1ULL) {
            if (op != XIP_EXIT_OPCODE ||
                (image[i].lh & 0777ULL) != 0ULL || image[i].rh != 0ULL)
                return 0;
        } else if (op != XIP_MOVEI_OPCODE || indirect || index) {
            return 0;
        }
    }
    return 1;
}

static int write_dxr(const char *name, struct linker *l, int purity_request,
                     int rt_required, int xip_mode, p10_ulong stack_words)
{
    p10_ulong tw, dw, bw, iw, rw;
    struct dobj_word *image;
    struct dobj_word *relmap;
    struct dobj_word h;
    p10_ulong pos;
    p10_ulong entry;
    p10_ulong flags;
    p10_ulong text_write_at;
    int i;
    FILE *f;

    if (layout(l, &tw, &dw, &bw) != 0)
        return -1;
    iw = tw + dw;
    /* Validate representability before encoding the 15-bit BSS
     * field and the complete fixed-base extent. Host images may use the full representable TEXT count. */
    if (iw == 0ULL || bw > DXR_BSS_MASK ||
        l->image_base + iw + bw > HALF_MASK + 1ULL) {
        fprintf(stderr, "dlink: DXR image or BSS exceeds supported extent\n");
        return -1;
    }
    rw = (iw + 35ULL) / 36ULL;
    image = (struct dobj_word *)calloc((size_t)iw, sizeof(*image));
    relmap = (struct dobj_word *)calloc((size_t)rw, sizeof(*relmap));
    if ((iw && image == NULL) || (rw && relmap == NULL)) {
        free(image); free(relmap); return -1;
    }
    for (i = 0; i < l->object_count; i++) {
        p10_ulong j;
        for (j = 0ULL; j < l->objects[i].obj.text_words; j++)
            if (l->objects[i].text_keep == NULL ||
                l->objects[i].text_keep[j])
                image[l->objects[i].text_base +
                    (l->objects[i].text_map != NULL ?
                    l->objects[i].text_map[j] : j)] =
                    l->objects[i].obj.text[j];
        for (j = 0ULL; j < l->objects[i].obj.data_words; j++)
            image[l->objects[i].data_base + j] = l->objects[i].obj.data[j];
    }
    if (apply_relocs(l, image, relmap, NULL) != 0) {
        free(image); free(relmap); return -1;
    }
    flags = rt_required ? DXR_F_RT_REQUIRED : 0ULL;
    if (definite_text_write(image, relmap, l->image_base, tw,
                            &text_write_at)) {
        if (purity_request == PURITY_PURE) {
            fprintf(stderr,
                    "dlink: --pure contradicted by definite TEXT write at %06llo\n",
                    text_write_at);
            free(image); free(relmap); return -1;
        }
    } else if (purity_request == PURITY_PURE) {
        flags |= DXR_F_PURE;
    }
    entry = l->image_base;
    for (i = 0; i < l->object_count; i++) {
        struct dobj_object *o;
        if (l->objects[i].obj.entry_symbol == 0ULL) continue;
        o = &l->objects[i].obj;
        if (o->entry_symbol > o->symbol_count) continue;
        {
            int di;
            int rel;
            di = find_def(l, o->symbols[o->entry_symbol - 1ULL].name);
            if (di < 0 || symbol_address(l, di, &entry, &rel) != 0) {
                free(image); free(relmap); return -1;
            }
        }
        break;
    }
    if (entry < l->image_base || entry - l->image_base >= iw) {
        fprintf(stderr, "dlink: entry point is outside linked image\n");
        free(image); free(relmap); return -1;
    }
    entry -= l->image_base;
    if (xip_mode && (l->image_base != XIP_HEADER_WORDS ||
        entry != 0ULL || dw != 0ULL || bw != 0ULL ||
        iw > XIP_FILE_WORDS - XIP_HEADER_WORDS ||
        !xip_instructions_safe(image, tw))) {
        fprintf(stderr, "dlink: XIP requires origin 020, entry 020, "
                        "MOVEI*/SYS_EXIT only, and no DATA/BSS\n");
        free(image); free(relmap); return -1;
    }
    if (!stack_words) {
        if (p10stack_bound(image, relmap, iw, tw, entry, &stack_words)) {
            free(image); free(relmap); return -1;
        }
        fprintf(stderr, "STACK_POLICY %s words=%llu\n", name, stack_words);
    }
    f = fopen(name, "wb");
    if (f == NULL) { free(image); free(relmap); return -1; }
    if (xip_mode) {
        struct dobj_word zero = dobj_word_halves(0ULL, 0ULL);
        /* Logical address equals offset in the MEMFS allocation, including
         * the two header words and 016 reserved low-core words. Pad to an
         * exact two-page extent, also forcing dedicated MEMFS allocation. */
        if (dobj_write_word(f, dobj_word_halves(XIP_MAGIC_LH, 0ULL)) != 0 ||
            dobj_write_word(f, dobj_word_halves(DXR_F_PURE,
                                                XIP_HEADER_WORDS)) != 0)
            goto bad;
        for (pos = 2ULL; pos < XIP_HEADER_WORDS; pos++)
            if (dobj_write_word(f, zero) != 0) goto bad;
        for (pos = 0ULL; pos < iw; pos++)
            if (dobj_write_word(f, image[pos]) != 0) goto bad;
        for (pos = XIP_HEADER_WORDS + iw; pos < XIP_FILE_WORDS; pos++)
            if (dobj_write_word(f, zero) != 0) goto bad;
        if (fclose(f) != 0) {
            remove(name); free(image); free(relmap); return -1;
        }
        free(image); free(relmap); return 0;
    }
    h = sixbit_word("DXR   ");
    h.rh = entry;
    if (dobj_write_word(f, h) != 0 ||
        dobj_write_word(f, dobj_word_halves(iw, (bw & DXR_BSS_MASK) | flags)) != 0 ||
        dobj_write_word(f, dobj_word_halves(tw, stack_words)) != 0) goto bad;
    for (pos = 0ULL; pos < iw; pos++) if (dobj_write_word(f, image[pos]) != 0) goto bad;
    for (pos = 0ULL; pos < rw; pos++) if (dobj_write_word(f, relmap[pos]) != 0) goto bad;
    if (fclose(f) != 0) { remove(name); free(image); free(relmap); return -1; }
    free(image); free(relmap); return 0;
bad:
    fclose(f); remove(name); free(image); free(relmap); return -1;
}

static int write_mres_object(const char *name, const char *package_symbol,
                             const char **exports, int export_count,
                             struct linker *l)
{
    p10_ulong tw, dw, bw, iw, rw, ew, pw;
    struct dobj_word *image;
    struct dobj_word *mresmap;
    struct dobj_object out;
    p10_ulong i;
    FILE *f;
    int rc;

    if (l->image_base != 0ULL) {
        fprintf(stderr, "dlink: MRES output requires link base 0\n");
        return -1;
    }
    if (package_symbol == NULL || package_symbol[0] == '\0' ||
        strlen(package_symbol) > DOBJ_NAME_MAX) {
        fprintf(stderr, "dlink: invalid MRES package symbol\n");
        return -1;
    }
    if (layout(l, &tw, &dw, &bw) != 0)
        return -1;
    iw = tw + dw;
    if (iw == 0ULL) {
        fprintf(stderr, "dlink: empty MRES image\n");
        return -1;
    }
    rw = (iw + 17ULL) / 18ULL;
    ew = ((p10_ulong)export_count + 1ULL) / 2ULL;
    pw = 3ULL + ew + iw + rw;
    /* The package is one DOBJ1 DATA section. Its header must encode
     * the complete image, exports and two-bit map without truncation. */
    if (pw > HALF_MASK) {
        fprintf(stderr, "dlink: MRES package exceeds DOBJ DATA extent\n");
        return -1;
    }
    image = (struct dobj_word *)calloc((size_t)iw, sizeof(*image));
    mresmap = (struct dobj_word *)calloc((size_t)rw, sizeof(*mresmap));
    if ((iw != 0ULL && image == NULL) || (rw != 0ULL && mresmap == NULL)) {
        free(image);
        free(mresmap);
        return -1;
    }
    for (i = 0ULL; i < (p10_ulong)l->object_count; i++) {
        p10_ulong j;
        struct link_object *lo = &l->objects[i];
        for (j = 0ULL; j < lo->obj.text_words; j++)
            if (lo->text_keep == NULL || lo->text_keep[j])
                image[lo->text_base +
                    (lo->text_map != NULL ? lo->text_map[j] : j)] =
                    lo->obj.text[j];
        for (j = 0ULL; j < lo->obj.data_words; j++)
            image[lo->data_base + j] = lo->obj.data[j];
    }
    if (apply_relocs(l, image, NULL, mresmap) != 0) {
        free(image);
        free(mresmap);
        return -1;
    }
    memset(&out, 0, sizeof(out));
    out.integer_abi = l->integer_abi;
    out.data_words = pw;
    out.data = (struct dobj_word *)calloc((size_t)pw, sizeof(*out.data));
    out.symbol_count = 1ULL;
    out.symbols = (struct dobj_symbol *)calloc(1U, sizeof(*out.symbols));
    if (out.data == NULL || out.symbols == NULL) {
        free(image);
        free(mresmap);
        dobj_free(&out);
        return -1;
    }
    out.data[0] = sixbit_word("MRES1 ");
    out.data[1] = dobj_word_halves(iw, bw);
    out.data[2] = dobj_word_halves(rw, (p10_ulong)export_count);
    for (i = 0ULL; i < (p10_ulong)export_count; i++) {
        int di;
        int relative;
        p10_ulong addr;
        p10_ulong wi;
        di = find_def(l, exports[i]);
        if (di < 0 || symbol_address(l, di, &addr, &relative) != 0 ||
            !relative || addr >= iw + bw) {
            fprintf(stderr, "dlink: invalid MRES export: %s\n", exports[i]);
            free(image);
            free(mresmap);
            dobj_free(&out);
            return -1;
        }
        wi = 3ULL + i / 2ULL;
        if ((i & 1ULL) == 0ULL)
            out.data[wi].lh = addr;
        else
            out.data[wi].rh = addr;
    }
    for (i = 0ULL; i < iw; i++)
        out.data[3ULL + ew + i] = image[i];
    for (i = 0ULL; i < rw; i++)
        out.data[3ULL + ew + iw + i] = mresmap[i];
    memcpy(out.symbols[0].name, package_symbol,
           strlen(package_symbol) + 1U);
    out.symbols[0].kind = DOBJ_SYM_DEF;
    out.symbols[0].sec = DOBJ_SEC_DATA;
    out.symbols[0].value = dobj_word_halves(0ULL, 0ULL);
    f = fopen(name, "wb");
    if (f == NULL) {
        perror(name);
        free(image);
        free(mresmap);
        dobj_free(&out);
        return -1;
    }
    rc = dobj_write(f, &out);
    if (fclose(f) != 0)
        rc = -1;
    if (rc != 0)
        remove(name);
    free(image);
    free(mresmap);
    dobj_free(&out);
    return rc;
}

/* Address imports are whitespace-delimited name/octal pairs. Consume
 * the complete tokens, not a scanf prefix: a malformed suffix must not
 * leave a partially accepted map. Accumulate within the target range
 * so the result does not depend on host unsigned-long width. */
static int read_abs_map_pair(FILE *f, char *sym, p10_ulong *value)
{
    size_t n = 0;
    int c;

    do { c = fgetc(f); } while (c != EOF && isspace(c));
    if (c == EOF)
        return ferror(f) ? -1 : 0;
    do {
        if (c < 041 || c > 0176 || n == DOBJ_NAME_MAX)
            return -1;
        sym[n++] = (char)c;
        c = fgetc(f);
    } while (c != EOF && !isspace(c));
    sym[n] = '\0';
    do { c = fgetc(f); } while (c != EOF && isspace(c));
    if (c < '0' || c > '7')
        return -1;
    *value = 0ULL;
    do {
        if (c < '0' || c > '7' ||
            *value > (HALF_MASK - (p10_ulong)(c - '0')) / 8ULL)
            return -1;
        *value = *value * 8ULL + (p10_ulong)(c - '0');
        c = fgetc(f);
    } while (c != EOF && !isspace(c));
    return ferror(f) ? -1 : 1;
}

static int add_abs_map(struct linker *l, const char *name)
{
    FILE *f;
    struct dobj_object obj;
    char sym[DOBJ_NAME_MAX + 1];
    p10_ulong value;
    p10_ulong cap;
    int rc;

    memset(&obj, 0, sizeof(obj));
    cap = 0ULL;
    f = fopen(name, "r");
    if (f == NULL) {
        perror(name);
        return -1;
    }
    while ((rc = read_abs_map_pair(f, sym, &value)) > 0) {
        struct dobj_symbol *nv;
        if (obj.symbol_count == cap) {
            p10_ulong ncap = cap == 0ULL ? 32ULL : cap * 2ULL;
            nv = (struct dobj_symbol *)realloc(obj.symbols,
                    (size_t)ncap * sizeof(*nv));
            if (nv == NULL) {
                fclose(f);
                dobj_free(&obj);
                return -1;
            }
            obj.symbols = nv;
            cap = ncap;
        }
        memset(&obj.symbols[obj.symbol_count], 0,
               sizeof(obj.symbols[obj.symbol_count]));
        memcpy(obj.symbols[obj.symbol_count].name, sym,
               strlen(sym) + 1U);
        obj.symbols[obj.symbol_count].kind = DOBJ_SYM_DEF;
        obj.symbols[obj.symbol_count].sec = DOBJ_SEC_ABS;
        obj.symbols[obj.symbol_count].value.rh = value;
        obj.symbol_count++;
    }
    if (rc < 0) {
        fprintf(stderr, "dlink: invalid absolute address map: %s\n", name);
        fclose(f);
        dobj_free(&obj);
        return -1;
    }
    fclose(f);
    if (add_object(l, &obj, NULL) != 0) {
        dobj_free(&obj);
        return -1;
    }
    return 0;
}

static void cleanup(struct linker *l)
{
    int i;
    for (i = 0; i < l->object_count; i++) {
        dobj_free(&l->objects[i].obj);
        free(l->objects[i].source_name);
        free(l->objects[i].text_map);
        free(l->objects[i].text_keep);
        free(l->objects[i].gc_regions);
    }
    for (i = 0; i < l->archive_count; i++) {
        dobj_archive_close(&l->archives[i].ar);
        fclose(l->archives[i].file);
        free(l->archives[i].loaded_offsets);
    }
    free(l->objects);
    free(l->archives);
    free(l->defs);
    free(l->folds);
}

static void usage(void)
{
    fprintf(stderr, "usage: dlink -o out.dxr [--integer-abi=71|72] [--pure] [--xip] [--rt-required] [--stack-auto | --stack-words N] [--daimos-uuo-relax] [--fold-plan file] [--strip-unused [--keep-symbol name] ... [--keep-imports file] ...] [-M out.map] [-b octal] [-A map] [-R out.dobj -N symbol [-X export] ...] input.dobj|library.darc ...\n"
                    "       dlink -R out.dobj -N package [-X export] ... [-M out.map] [-A map] [--fold-plan file] inputs...\n"
                    "       dlink --extended text data bss [--integer-abi=71|72] -o out.p10x [-M map] inputs...\n");
}

int main(int argc, char **argv)
{
    struct linker l;
    const char *out;
    const char *map;
    const char *abs_maps[32];
    const char *mres_out;
    const char *mres_symbol;
    const char *fold_plan;
    const char *mres_exports[32];
    const char *keep_symbols[256];
    const char *keep_imports[32];
    int import_count = 0;
    int keep_count = 0;
    int strip_unused = 0;
    int abs_map_count;
    int mres_export_count;
    int i;
    int first;
    int rc;
    int purity_request;
    int rt_required;
    p10_ulong stack_words = 1024ULL;
    int stack_option = 0;
    int xip_mode;
    int fixed_base_option = 0;

    memset(&l, 0, sizeof(l));
    out = NULL;
    map = NULL;
    abs_map_count = 0;
    mres_out = NULL;
    mres_symbol = NULL;
    fold_plan = NULL;
    mres_export_count = 0;
    l.image_base = 0ULL;
    l.daimos_uuo_relax = 0;
    purity_request = PURITY_UNKNOWN;
    rt_required = 0;
    xip_mode = 0;
    first = 1;
    while (first < argc && argv[first][0] == '-') {
        if (strcmp(argv[first], "-o") == 0 && first + 1 < argc) {
            out = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "--extended") == 0 &&
                   first + 3 < argc && !l.extended) {
            int sec;
            for (sec = DOBJ_SEC_TEXT; sec <= DOBJ_SEC_BSS; ++sec) {
                char *endp;
                const char *arg = argv[first + sec];
                p10_ulong v = strtoull(arg, &endp, 8);
                if (!*arg || *endp != '\0' || v > DOBJ_ADDR30_MASK ||
                    *arg < '0' || *arg > '7') {
                    usage(); return 1;
                }
                l.extended_bases[sec] = v;
            }
            l.extended = 1;
            first += 4;
        } else if (strcmp(argv[first], "--integer-abi=71") == 0 ||
                   strcmp(argv[first], "--integer-abi=72") == 0) {
            int abi = strcmp(argv[first], "--integer-abi=72") == 0 ?
                      DOBJ_ABI_RAW72 : DOBJ_ABI_NATIVE71;
            if (l.integer_abi != DOBJ_ABI_UNSPECIFIED && l.integer_abi != abi) {
                fprintf(stderr, "dlink: conflicting integer ABI options\n");
                return 1;
            }
            l.integer_abi = abi;
            first++;
        } else if (strcmp(argv[first], "--pure") == 0) {
            purity_request = PURITY_PURE;
            first++;
        } else if (strcmp(argv[first], "--xip") == 0) {
            xip_mode = 1;
            first++;
        } else if (strcmp(argv[first], "--stack-auto") == 0) {
            if (stack_option) { usage(); return 1; }
            stack_option = 1;
            stack_words = 0ULL;
            first++;
        } else if (strcmp(argv[first], "--stack-words") == 0 && first + 1 < argc) {
            char *end;
            const char *value = argv[first + 1];
            if (stack_option) { usage(); return 1; }
            stack_option = 1;
            stack_words = strtoull(value, &end, 10);
            if (*value < '0' || *value > '9' || *end != '\0' ||
                stack_words == 0ULL || stack_words > 1024ULL) {
                usage(); return 1;
            }
            first += 2;
        } else if (strcmp(argv[first], "--rt-required") == 0) {
            rt_required = 1;
            first++;
        } else if (strcmp(argv[first], "--daimos-uuo-relax") == 0) {
            l.daimos_uuo_relax = 1;
            first++;
        } else if (strcmp(argv[first], "--strip-unused") == 0) {
            strip_unused = 1;
            first++;
        } else if (strcmp(argv[first], "--keep-symbol") == 0 &&
                   first + 1 < argc) {
            if (keep_count >= 256 || !argv[first + 1][0]) {
                usage(); return 1;
            }
            keep_symbols[keep_count++] = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "--keep-imports") == 0 &&
                   first + 1 < argc) {
            if (import_count >= 32 || !argv[first + 1][0]) {
                usage(); return 1;
            }
            keep_imports[import_count++] = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "--fold-plan") == 0 &&
                   first + 1 < argc) {
            fold_plan = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "-M") == 0 && first + 1 < argc) {
            map = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "-b") == 0 && first + 1 < argc) {
            char *endp;
            p10_ulong v = strtoull(argv[first + 1], &endp, 8);
            if (*endp != '\0' || v > HALF_MASK) { usage(); return 1; }
            l.image_base = v;
            fixed_base_option = 1;
            first += 2;
        } else if (strcmp(argv[first], "-A") == 0 && first + 1 < argc) {
            if (abs_map_count >= 32) { usage(); return 1; }
            abs_maps[abs_map_count++] = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "-R") == 0 && first + 1 < argc) {
            mres_out = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "-N") == 0 && first + 1 < argc) {
            mres_symbol = argv[first + 1];
            first += 2;
        } else if (strcmp(argv[first], "-X") == 0 && first + 1 < argc) {
            if (mres_export_count >= 32) { usage(); return 1; }
            mres_exports[mres_export_count++] = argv[first + 1];
            first += 2;
        } else {
            usage();
            return 1;
        }
    }
    if (l.extended && (purity_request != PURITY_UNKNOWN || xip_mode ||
        rt_required || l.daimos_uuo_relax || fold_plan ||
        fixed_base_option || abs_map_count || mres_out || mres_symbol ||
        mres_export_count)) {
        fprintf(stderr, "dlink: --extended incompatible with legacy image options\n");
        return 1;
    }
    /* -R without -o explicitly requests an MRES package only. MRES's
     * two-bit relocation map can encode LH18, unlike the DXR map. Never
     * silently omit a requested DXR or ignore DXR-only flags. */
    if ((out == NULL && (mres_out == NULL || l.extended ||
         purity_request != PURITY_UNKNOWN || xip_mode || rt_required)) ||
        first >= argc ||
        ((mres_out == NULL) != (mres_symbol == NULL)) ||
        (xip_mode && (purity_request != PURITY_PURE || rt_required ||
                      mres_out != NULL || mres_symbol != NULL ||
                      mres_export_count != 0))) { usage(); return 1; }
    if (((keep_count || import_count) && !strip_unused) ||
        (strip_unused && (l.extended || abs_map_count || mres_out ||
                          mres_symbol || mres_export_count || xip_mode))) {
        fprintf(stderr, "dlink: --strip-unused requires ordinary DXR linking\n");
        return 1;
    }
    if (!stack_words && (!out || l.image_base != 020ULL || mres_out || xip_mode || l.extended)) {
        fprintf(stderr, "dlink: --stack-auto requires ordinary DXR at base 020\n");
        return 1;
    }
    rc = 1;
    for (i = 0; i < abs_map_count; i++)
        if (add_abs_map(&l, abs_maps[i]) != 0) goto done;
    for (i = first; i < argc; i++) {
        FILE *f;
        f = fopen(argv[i], "rb");
        if (f == NULL) { perror(argv[i]); goto done; }
        if (dobj_is_object(f)) {
            struct dobj_object obj;
            if (fseek(f, 0LL, SEEK_SET) != 0 || dobj_read(f, &obj) != 0) {
                fclose(f); goto done;
            }
            fclose(f);
            if (add_object(&l, &obj, argv[i]) != 0) {
                dobj_free(&obj);
                goto done;
            }
        } else if (dobj_is_archive(f)) {
            struct link_archive *a;
            if (l.archive_count == l.archive_cap) {
                void *p;
                p = grow_array(l.archives, &l.archive_cap, sizeof(l.archives[0]));
                if (p == NULL) { fclose(f); goto done; }
                l.archives = (struct link_archive *)p;
            }
            a = &l.archives[l.archive_count];
            memset(a, 0, sizeof(*a));
            a->file = f;
            if (dobj_archive_open(f, &a->ar) != 0) { fclose(f); goto done; }
            l.archive_count++;
        } else {
            fprintf(stderr, "dlink: unknown input format: %s\n", argv[i]);
            fclose(f); goto done;
        }
    }
    if (strip_unused) {
        if (strip_mark_objects(&l, keep_symbols, keep_count,
                                  keep_imports, import_count) != 0)
            goto done;
    } else if (resolve_archives(&l) != 0 || check_undefined(&l) != 0)
        goto done;
    if (fold_plan != NULL) {
        for (i = 0; i < l.object_count; ++i) {
            if (l.objects[i].obj.format == DOBJ_FORMAT_WORD36) {
                fprintf(stderr, "dlink: fold plans do not support DOBJ3 yet\n");
                goto done;
            }
        }
    }
    if (fold_plan != NULL && load_fold_plan(&l, fold_plan) != 0)
        goto done;
    if (strip_unused && (strip_discard_objects(&l) != 0 ||
                         strip_discard_regions(&l) != 0 ||
                         check_undefined(&l) != 0))
        goto done;
    if ((fold_plan != NULL || strip_unused) && prepare_text_maps(&l) != 0)
        goto done;
    if (out != NULL && (l.extended ? write_p10x(out, &l) :
         write_dxr(out, &l, purity_request, rt_required, xip_mode, stack_words)) != 0) {
        fprintf(stderr, "dlink: link failed\n");
        goto done;
    }
    if (mres_out != NULL &&
        write_mres_object(mres_out, mres_symbol, mres_exports,
                          mres_export_count, &l) != 0) {
        fprintf(stderr, "dlink: cannot write MRES package object\n");
        if (out != NULL) remove(out);
        goto done;
    }
    /* Both image writers perform layout before the address map is emitted. */
    if (map != NULL && write_map(map, &l) != 0) {
        fprintf(stderr, "dlink: cannot write map\n");
        if (out != NULL) remove(out);
        if (mres_out != NULL) remove(mres_out);
        goto done;
    }
    rc = 0;
done:
    cleanup(&l);
    return rc;
}
