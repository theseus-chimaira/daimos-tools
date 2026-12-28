#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#include "dobj.h"
#include "p10-host.h"

#define DEFAULT_MIN_WORDS 4ULL

struct input {
        const char *name;
        struct dobj_object obj;
        const struct dobj_reloc **reloc_at;
};

struct name_list {
        char **name;
        p10_ulong count;
        p10_ulong cap;
};

struct removed_range {
        char *object;
        p10_ulong off;
        p10_ulong words;
};

struct removed_list {
        struct removed_range *range;
        p10_ulong count;
        p10_ulong cap;
};

struct cross_candidate {
        int donor;
        p10_ulong donor_off;
        int anchor;
        p10_ulong anchor_off;
        p10_ulong words;
        p10_ulong save;
        int one_jrst;
        const char *function;
};

struct occurrence {
        int input;
        p10_ulong off;
        int removable;
};

struct group {
        p10_ulong words;
        p10_ulong ordinal;
        struct occurrence *occ;
        p10_ulong count;
        p10_ulong cap;
};

static void
usage(void)
{
        fprintf(stderr,
            "usage: p10fold [-m min-words] [-P fold.plan] object.dobj ...\n"
            "       p10fold [-m min-words] -a anchor.dobj [-a anchor.dobj ...]\n"
            "           [-x anchor.fold] [-C cold.list] donor.dobj ...\n");
}

static int
name_list_add(struct name_list *l, const char *name)
{
        char **p;
        char *s;
        p10_ulong cap;

        if (l->count == l->cap) {
                cap = l->cap ? l->cap * 2ULL : 8ULL;
                p = (char **)realloc(l->name, (size_t)cap * sizeof(*p));
                if (p == NULL)
                        return -1;
                l->name = p;
                l->cap = cap;
        }
        s = (char *)malloc(strlen(name) + 1U);
        if (s == NULL)
                return -1;
        strcpy(s, name);
        l->name[l->count++] = s;
        return 0;
}

static void
name_list_free(struct name_list *l)
{
        p10_ulong i;

        for (i = 0ULL; i < l->count; i++)
                free(l->name[i]);
        free(l->name);
        memset(l, 0, sizeof(*l));
}

static int
load_name_list(struct name_list *l, const char *name)
{
        FILE *f;
        char line[1024];

        f = fopen(name, "r");
        if (f == NULL) {
                perror(name);
                return -1;
        }
        while (fgets(line, sizeof(line), f) != NULL) {
                char *p = line;
                char *e;

                p[strcspn(p, "\r\n")] = '\0';
                while (*p == ' ' || *p == '\t')
                        p++;
                if (*p == '\0' || *p == '#')
                        continue;
                e = p + strlen(p);
                while (e > p && (e[-1] == ' ' || e[-1] == '\t'))
                        *--e = '\0';
                if (strchr(p, ' ') != NULL || strchr(p, '\t') != NULL) {
                        fprintf(stderr, "p10fold: malformed cold-list line: %s\n",
                            p);
                        fclose(f);
                        return -1;
                }
                if (name_list_add(l, p) != 0) {
                        fclose(f);
                        return -1;
                }
        }
        if (ferror(f)) {
                fclose(f);
                return -1;
        }
        return fclose(f) == 0 ? 0 : -1;
}

static int
name_list_has(const struct name_list *l, const char *name)
{
        p10_ulong i;

        if (name == NULL)
                return 0;
        for (i = 0ULL; i < l->count; i++)
                if (strcmp(l->name[i], name) == 0)
                        return 1;
        return 0;
}

static int
reloc_half(int type)
{
        if (type == DOBJ_RELOC_LOCAL_RH18 ||
            type == DOBJ_RELOC_SYMBOL_RH18)
                return 0;
        if (type == DOBJ_RELOC_LOCAL_LH18 ||
            type == DOBJ_RELOC_SYMBOL_LH18)
                return 1;
        return -1;
}

static int
half_equal(const struct input *a, p10_ulong ao,
    const struct input *b, p10_ulong bo, p10_ulong abase,
    p10_ulong bbase, p10_ulong span, int half)
{
        const struct dobj_reloc *ar;
        const struct dobj_reloc *br;
        p10_ulong aw;
        p10_ulong bw;

        ar = a->reloc_at[ao * 2ULL + (p10_ulong)half];
        br = b->reloc_at[bo * 2ULL + (p10_ulong)half];
        aw = half ? a->obj.text[ao].lh : a->obj.text[ao].rh;
        bw = half ? b->obj.text[bo].lh : b->obj.text[bo].rh;
        if (ar == NULL || br == NULL)
                return ar == br && aw == bw;
        if (ar->type != br->type)
                return 0;
        if (ar->type == DOBJ_RELOC_SYMBOL_RH18 ||
            ar->type == DOBJ_RELOC_SYMBOL_LH18) {
                const struct dobj_symbol *as;
                const struct dobj_symbol *bs;

                if (ar->symbol == 0ULL || ar->symbol > a->obj.symbol_count ||
                    br->symbol == 0ULL || br->symbol > b->obj.symbol_count)
                        return 0;
                as = &a->obj.symbols[ar->symbol - 1ULL];
                bs = &b->obj.symbols[br->symbol - 1ULL];
                if (strcmp(as->name, bs->name) != 0 ||
                    ar->addend.lh != br->addend.lh ||
                    ar->addend.rh != br->addend.rh)
                        return 0;
        } else {
                int ain;
                int bin;

                if (ar->target_sec != br->target_sec)
                        return 0;
                ain = ar->target_sec == DOBJ_SEC_TEXT &&
                    ar->addend.rh >= abase &&
                    ar->addend.rh < abase + span;
                bin = br->target_sec == DOBJ_SEC_TEXT &&
                    br->addend.rh >= bbase &&
                    br->addend.rh < bbase + span;
                if (ain != bin)
                        return 0;
                if (ain) {
                        if (ar->addend.rh - abase != br->addend.rh - bbase ||
                            ar->addend.lh != br->addend.lh)
                                return 0;
                } else if (a != b ||
                    ar->addend.lh != br->addend.lh ||
                    ar->addend.rh != br->addend.rh) {
                        return 0;
                }
        }
        return 1;
}

static int
word_equal(const struct input *a, p10_ulong ao,
    const struct input *b, p10_ulong bo, p10_ulong abase,
    p10_ulong bbase, p10_ulong span)
{
        return half_equal(a, ao, b, bo, abase, bbase, span, 0) &&
            half_equal(a, ao, b, bo, abase, bbase, span, 1);
}

static int
range_equal(const struct input *a, p10_ulong abase,
    const struct input *b, p10_ulong bbase, p10_ulong words)
{
        p10_ulong i;

        for (i = 0ULL; i < words; i++)
                if (!word_equal(a, abase + i, b, bbase + i,
                    abase, bbase, words))
                        return 0;
        return 1;
}

static const char *
symbol_at(const struct input *in, p10_ulong off)
{
        p10_ulong i;

        for (i = 0ULL; i < in->obj.symbol_count; i++) {
                const struct dobj_symbol *s = &in->obj.symbols[i];

                if (DOBJ_SYMBOL_DEFINED(s->kind) && s->sec == DOBJ_SEC_TEXT &&
                    s->value.rh == off)
                        return s->name;
        }
        return NULL;
}

static const char *
enclosing_symbol(const struct input *in, p10_ulong off)
{
        p10_ulong i;
        p10_ulong best = 0ULL;
        const char *name = NULL;

        for (i = 0ULL; i < in->obj.symbol_count; i++) {
                const struct dobj_symbol *s = &in->obj.symbols[i];

                if (!DOBJ_SYMBOL_DEFINED(s->kind) || s->sec != DOBJ_SEC_TEXT ||
                    s->value.rh > off)
                        continue;
                if (name == NULL || s->value.rh >= best) {
                        best = s->value.rh;
                        name = s->name;
                }
        }
        return name;
}

static p10_ulong
next_symbol(const struct input *in, p10_ulong off)
{
        p10_ulong i;
        p10_ulong next = in->obj.text_words;

        for (i = 0ULL; i < in->obj.symbol_count; i++) {
                const struct dobj_symbol *s = &in->obj.symbols[i];

                if (DOBJ_SYMBOL_DEFINED(s->kind) && s->sec == DOBJ_SEC_TEXT &&
                    s->value.rh > off && s->value.rh < next)
                        next = s->value.rh;
        }
        return next;
}

static p10_ulong
opcode_at(const struct input *in, p10_ulong off)
{
        return (in->obj.text[off].lh >> 9) & 0777ULL;
}

static int
unconditional_end(const struct input *in, p10_ulong off)
{
        p10_ulong op = opcode_at(in, off);

        /*
         * JRST and POPJ end the current sequential path.  Keep this list
         * deliberately short: a missed opportunity is preferable to calling
         * a conditional or skip-dependent path free.
         */
        return op == 0254ULL || op == 0263ULL;
}

static int
may_skip_next(const struct input *in, p10_ulong off)
{
        p10_ulong op = opcode_at(in, off);
        p10_ulong condition;
        p10_ulong io_function;

        /* XCT can execute a skip and propagate it to the next word. */
        if (op == 0256ULL)
                return 1;
        /*
         * PDP-10 I/O instructions encode their eight functions in the AC
         * field, not in the nine-bit opcode.  BLKI/BLKO can skip on block
         * completion; CONSZ/CONSO skip on device status.  Omitting these
         * silently redirects the skip fall-through when two polling loops
         * have identical CONSO/JRST prefixes but different continuations.
         */
        if (op >= 0700ULL && op <= 0777ULL) {
                io_function = (in->obj.text[off].lh >> 5) & 07ULL;
                return io_function == 0ULL || io_function == 2ULL ||
                    io_function == 6ULL || io_function == 7ULL;
        }

        if ((op >= 0300ULL && op <= 0317ULL) || /* CAI, CAM */
            (op >= 0330ULL && op <= 0337ULL) || /* SKIP */
            (op >= 0350ULL && op <= 0357ULL) || /* AOS */
            (op >= 0370ULL && op <= 0377ULL) || /* SOS */
            (op >= 0600ULL && op <= 0677ULL)) { /* TR/TL tests */
                condition = op & 07ULL;
                return condition != 0ULL;
        }
        return 0;
}

/*
 * A final JRST/POPJ is not a true sequential terminator when the preceding
 * instruction can skip over it.  Folding such a prefix onto another copy
 * would redirect the skip path into the anchor's unrelated fall-through
 * continuation.  PDP-10 skip instructions skip exactly one word, so only
 * the immediate predecessor must be checked here.
 */
static int
block_ends_path(const struct input *in, p10_ulong off,
    p10_ulong words)
{
        if (words == 0ULL || !unconditional_end(in, off + words - 1ULL))
                return 0;
        return words == 1ULL || !may_skip_next(in, off + words - 2ULL);
}

static int
isolated_block(const struct input *in, p10_ulong off,
    p10_ulong words)
{
        p10_ulong i;

        if (words == 0ULL)
                return 0;
        if (off != 0ULL) {
                if (!unconditional_end(in, off - 1ULL))
                        return 0;
                /* A PDP-10 skip at OFF-2 can skip the apparent JRST/POPJ
                 * terminator at OFF-1 and enter OFF directly.  That edge is
                 * implicit in the instruction stream and has no relocation
                 * for DLINK to retarget when this block is removed.  Treat
                 * it exactly like the symmetric skip-over-terminator case
                 * checked by block_ends_path(). */
                if (off >= 2ULL && may_skip_next(in, off - 2ULL))
                        return 0;
        }
        if (!block_ends_path(in, off, words))
                return 0;
        /*
         * A removed copy must have a single legal entry.  Reject labels and
         * local TEXT relocations into its interior; otherwise some control
         * path could bypass the entry we intend to retarget.
         */
        for (i = 0ULL; i < in->obj.symbol_count; i++) {
                const struct dobj_symbol *s = &in->obj.symbols[i];

                if (DOBJ_SYMBOL_DEFINED(s->kind) && s->sec == DOBJ_SEC_TEXT &&
                    s->value.rh > off && s->value.rh < off + words)
                        return 0;
        }
        for (i = 0ULL; i < in->obj.reloc_count; i++) {
                const struct dobj_reloc *r = &in->obj.relocs[i];

                if ((r->type == DOBJ_RELOC_LOCAL_RH18 ||
                    r->type == DOBJ_RELOC_LOCAL_LH18) &&
                    r->target_sec == DOBJ_SEC_TEXT &&
                    r->addend.rh > off && r->addend.rh < off + words &&
                    (r->loc_sec != DOBJ_SEC_TEXT || r->offset < off ||
                    r->offset >= off + words))
                        return 0;
        }
        return 1;
}

static int
removable_block(const struct input *in, p10_ulong off,
    p10_ulong words)
{
        /*
         * Keep named entries address-stable.  Unnamed isolated blocks may be
         * removed by retargeting their existing incoming transfers.
         */
        return symbol_at(in, off) == NULL &&
            isolated_block(in, off, words);
}

static int
jump_foldable_block(const struct input *in, p10_ulong off,
    p10_ulong words)
{
        p10_ulong i;

        if (words < 2ULL || off + words > in->obj.text_words ||
            !block_ends_path(in, off, words))
                return 0;
        /* A preceding skip can enter the second word without executing
         * the retained JRST. That implicit edge cannot be relocated. */
        if (off != 0ULL && may_skip_next(in, off - 1ULL))
                return 0;
        /*
         * Word zero remains present and becomes the JRST to the external
         * anchor.  No independently reachable address may therefore live in
         * the words which will be removed after it.
         */
        for (i = 0ULL; i < in->obj.symbol_count; i++) {
                const struct dobj_symbol *s = &in->obj.symbols[i];

                if (DOBJ_SYMBOL_DEFINED(s->kind) && s->sec == DOBJ_SEC_TEXT &&
                    s->value.rh > off && s->value.rh < off + words)
                        return 0;
        }
        for (i = 0ULL; i < in->obj.reloc_count; i++) {
                const struct dobj_reloc *r = &in->obj.relocs[i];

                if ((r->type == DOBJ_RELOC_LOCAL_RH18 ||
                    r->type == DOBJ_RELOC_LOCAL_LH18) &&
                    r->target_sec == DOBJ_SEC_TEXT &&
                    r->addend.rh > off && r->addend.rh < off + words &&
                    (r->loc_sec != DOBJ_SEC_TEXT || r->offset < off ||
                    r->offset >= off + words))
                        return 0;
        }
        return 1;
}

static int
removed_list_add(struct removed_list *l, const char *object,
    p10_ulong off, p10_ulong words)
{
        struct removed_range *p;
        char *s;
        p10_ulong cap;

        if (l->count == l->cap) {
                cap = l->cap ? l->cap * 2ULL : 16ULL;
                p = (struct removed_range *)realloc(l->range,
                    (size_t)cap * sizeof(*p));
                if (p == NULL)
                        return -1;
                l->range = p;
                l->cap = cap;
        }
        s = (char *)malloc(strlen(object) + 1U);
        if (s == NULL)
                return -1;
        strcpy(s, object);
        l->range[l->count].object = s;
        l->range[l->count].off = off;
        l->range[l->count].words = words;
        l->count++;
        return 0;
}

static void
removed_list_free(struct removed_list *l)
{
        p10_ulong i;

        for (i = 0ULL; i < l->count; i++)
                free(l->range[i].object);
        free(l->range);
        memset(l, 0, sizeof(*l));
}

static int
load_removed_plan(struct removed_list *l, const char *name)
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
                char *kind, *object, *off, *anchor, *aoff, *words, *extra;
                char *end;
                p10_ulong ov, wv;

                line[strcspn(line, "\r\n")] = '\0';
                if (first_line) {
                        first_line = 0;
                        if (strcmp(line, "P10FOLD1") != 0) {
                                fprintf(stderr,
                                    "p10fold: bad anchor fold-plan header\n");
                                fclose(f);
                                return -1;
                        }
                        continue;
                }
                if (line[0] == '\0')
                        continue;
                /* Preserve empty fields and reject trailing tab fields. */
                {
                        char *fields[6];
                        char *cursor = line;
                        unsigned i;

                        for (i = 0; i < 6; ++i) {
                                char *tab;

                                fields[i] = cursor;
                                tab = strchr(cursor, '\t');
                                if (i == 5) {
                                        if (tab != NULL)
                                                break;
                                } else {
                                        if (tab == NULL)
                                                break;
                                        *tab = '\0';
                                        cursor = tab + 1;
                                }
                        }
                        kind = i == 6 ? fields[0] : NULL;
                        object = i == 6 ? fields[1] : NULL;
                        off = i == 6 ? fields[2] : NULL;
                        anchor = i == 6 ? fields[3] : NULL;
                        aoff = i == 6 ? fields[4] : NULL;
                        words = i == 6 ? fields[5] : NULL;
                        extra = NULL;
                }
                if (kind == NULL || strcmp(kind, "FOLD") != 0 ||
                    object == NULL || off == NULL || anchor == NULL ||
                    aoff == NULL || words == NULL || extra != NULL ||
                    *object == '\0' || *off == '\0' ||
                    *anchor == '\0' || *aoff == '\0' ||
                    *words == '\0') {
                        fprintf(stderr,
                            "p10fold: malformed anchor fold-plan line\n");
                        fclose(f);
                        return -1;
                }
                ov = strtoull(off, &end, 8);
                if (*off == '\0' || *end != '\0') {
                        fclose(f);
                        return -1;
                }
                wv = strtoull(words, &end, 8);
                if (*words == '\0' || *end != '\0' || wv == 0ULL) {
                        fclose(f);
                        return -1;
                }
                if (removed_list_add(l, object, ov, wv) != 0) {
                        fclose(f);
                        return -1;
                }
        }
        if (ferror(f) || first_line) {
                fclose(f);
                return -1;
        }
        return fclose(f) == 0 ? 0 : -1;
}

static int
anchor_range_survives(const struct removed_list *l, const char *object,
    p10_ulong off, p10_ulong words)
{
        p10_ulong i;
        const char *obase = strrchr(object, '/');

        obase = obase != NULL ? obase + 1 : object;

        for (i = 0ULL; i < l->count; i++) {
                const struct removed_range *r = &l->range[i];
                const char *rbase = strrchr(r->object, '/');

                rbase = rbase != NULL ? rbase + 1 : r->object;
                /*
                 * Build systems commonly spell the same object once with an
                 * absolute path and once relative to the working directory.
                 * A basename match is deliberately conservative here: a
                 * collision can only exclude a candidate, never admit an
                 * anchor which the supplied fold plan removed.
                 */
                if (strcmp(r->object, object) != 0 &&
                    strcmp(rbase, obase) != 0)
                        continue;
                if (off < r->off + r->words && off + words > r->off)
                        return 0;
        }
        return 1;
}

static int
same_occurrence(const struct occurrence *a, const struct occurrence *b)
{
        return a->input == b->input && a->off == b->off;
}

static int
group_add(struct group *g, int input, p10_ulong off, int removable)
{
        struct occurrence o;
        p10_ulong i;

        o.input = input;
        o.off = off;
        o.removable = removable;
        for (i = 0ULL; i < g->count; i++)
                if (same_occurrence(&g->occ[i], &o)) {
                        if (removable)
                                g->occ[i].removable = 1;
                        return 0;
                }
        if (g->count == g->cap) {
                p10_ulong cap = g->cap ? g->cap * 2ULL : 4ULL;
                struct occurrence *p = (struct occurrence *)realloc(g->occ,
                    (size_t)cap * sizeof(*p));

                if (p == NULL)
                        return -1;
                g->occ = p;
                g->cap = cap;
        }
        g->occ[g->count++] = o;
        return 0;
}

static int
group_equivalent(const struct group *g, const struct input *inputs,
    int ai, p10_ulong ao, int bi, p10_ulong bo, p10_ulong words)
{
        if (g->words != words || g->count == 0ULL)
                return 0;
        return range_equal(&inputs[g->occ[0].input], g->occ[0].off,
            &inputs[ai], ao, words) &&
            range_equal(&inputs[g->occ[0].input], g->occ[0].off,
            &inputs[bi], bo, words);
}

static int
add_zero_group(struct group **groupsp, p10_ulong *countp,
    p10_ulong *capp, const struct input *inputs, int ai, p10_ulong ao,
    int ar, int bi, p10_ulong bo, int br, p10_ulong words)
{
        struct group *groups = *groupsp;
        p10_ulong i;

        for (i = 0ULL; i < *countp; i++) {
                if (!group_equivalent(&groups[i], inputs, ai, ao, bi, bo,
                    words))
                        continue;
                if (group_add(&groups[i], ai, ao, ar) != 0 ||
                    group_add(&groups[i], bi, bo, br) != 0)
                        return -1;
                return 0;
        }
        if (*countp == *capp) {
                p10_ulong cap = *capp ? *capp * 2ULL : 16ULL;
                struct group *p = (struct group *)realloc(groups,
                    (size_t)cap * sizeof(*p));

                if (p == NULL)
                        return -1;
                groups = p;
                *groupsp = groups;
                *capp = cap;
        }
        memset(&groups[*countp], 0, sizeof(groups[*countp]));
        groups[*countp].words = words;
        groups[*countp].ordinal = *countp;
        if (group_add(&groups[*countp], ai, ao, ar) != 0 ||
            group_add(&groups[*countp], bi, bo, br) != 0)
                return -1;
        (*countp)++;
        return 0;
}

static int
cross_candidate_add(struct cross_candidate **cp, p10_ulong *countp,
    p10_ulong *capp, const struct cross_candidate *c)
{
        struct cross_candidate *p;
        p10_ulong i;
        p10_ulong cap;

        for (i = 0ULL; i < *countp; i++) {
                struct cross_candidate *old = &(*cp)[i];

                if (old->donor != c->donor ||
                    old->donor_off != c->donor_off ||
                    old->words != c->words)
                        continue;
                if (c->save > old->save ||
                    (c->save == old->save && c->one_jrst < old->one_jrst) ||
                    (c->save == old->save && c->one_jrst == old->one_jrst &&
                    (c->anchor < old->anchor ||
                    (c->anchor == old->anchor &&
                    c->anchor_off < old->anchor_off))))
                        *old = *c;
                return 0;
        }
        if (*countp == *capp) {
                cap = *capp ? *capp * 2ULL : 32ULL;
                p = (struct cross_candidate *)realloc(*cp,
                    (size_t)cap * sizeof(*p));
                if (p == NULL)
                        return -1;
                *cp = p;
                *capp = cap;
        }
        (*cp)[(*countp)++] = *c;
        return 0;
}

static int
cross_candidate_cmp(const void *av, const void *bv)
{
        const struct cross_candidate *a =
            (const struct cross_candidate *)av;
        const struct cross_candidate *b =
            (const struct cross_candidate *)bv;
        p10_ulong ae = a->donor_off + a->words;
        p10_ulong be = b->donor_off + b->words;

        if (a->donor != b->donor)
                return a->donor < b->donor ? -1 : 1;
        if (ae != be)
                return ae < be ? -1 : 1;
        if (a->donor_off != b->donor_off)
                return a->donor_off < b->donor_off ? -1 : 1;
        if (a->save != b->save)
                return a->save > b->save ? -1 : 1;
        if (a->one_jrst != b->one_jrst)
                return a->one_jrst < b->one_jrst ? -1 : 1;
        if (a->anchor != b->anchor)
                return a->anchor < b->anchor ? -1 : 1;
        if (a->anchor_off != b->anchor_off)
                return a->anchor_off < b->anchor_off ? -1 : 1;
        return 0;
}

static int
cross_analyze(struct input *inputs, int count, int anchor_count,
    p10_ulong min_words, const struct name_list *cold,
    const struct removed_list *removed)
{
        struct cross_candidate *cand = NULL;
        p10_ulong cand_count = 0ULL;
        p10_ulong cand_cap = 0ULL;
        p10_ulong rejected_hot = 0ULL;
        p10_ulong rejected_shape = 0ULL;
        p10_ulong raw_zero = 0ULL;
        p10_ulong raw_cold = 0ULL;
        int ai, bi;

        printf("P10FOLD CROSS-DOMAIN ANALYSIS\n");
        printf("MINIMUM RUN: %llu WORDS\n", min_words);
        printf("READ-ONLY ANCHORS: %d OBJECTS\n", anchor_count);
        printf("DONORS: %d OBJECTS\n", count - anchor_count);
        printf("ONE-JRST POLICY: EXPLICIT COLD-SYMBOL ALLOWLIST\n\n");

        for (ai = 0; ai < anchor_count; ai++) {
                p10_ulong ao;

                for (ao = 0ULL;
                    ao + min_words <= inputs[ai].obj.text_words; ao++) {
                        for (bi = anchor_count; bi < count; bi++) {
                                p10_ulong bo;

                                for (bo = 0ULL;
                                    bo + min_words <= inputs[bi].obj.text_words;
                                    bo++) {
                                        p10_ulong max;
                                        p10_ulong n;
                                        p10_ulong suboff;

                                        if (!range_equal(&inputs[ai], ao,
                                            &inputs[bi], bo, min_words))
                                                continue;
                                        if (ao != 0ULL && bo != 0ULL &&
                                            range_equal(&inputs[ai], ao - 1ULL,
                                            &inputs[bi], bo - 1ULL,
                                            min_words + 1ULL))
                                                continue;
                                        max = inputs[ai].obj.text_words - ao;
                                        if (inputs[bi].obj.text_words - bo < max)
                                                max = inputs[bi].obj.text_words - bo;
                                        n = min_words;
                                        while (n < max &&
                                            range_equal(&inputs[ai], ao,
                                            &inputs[bi], bo, n + 1ULL))
                                                n++;

                                        for (suboff = 0ULL;
                                            suboff + min_words <= n; suboff++) {
                                                p10_ulong subn;
                                                for (subn = min_words;
                                                    suboff + subn <= n; subn++) {
                                                        struct cross_candidate c;
                                                        const char *func;
                                                        int removable;

                                                        if (!anchor_range_survives(
                                                            removed,
                                                            inputs[ai].name,
                                                            ao + suboff, subn))
                                                                continue;
                                                        removable = removable_block(
                                                            &inputs[bi],
                                                            bo + suboff, subn);
                                                        memset(&c, 0, sizeof(c));
                                                        c.donor = bi;
                                                        c.donor_off = bo + suboff;
                                                        c.anchor = ai;
                                                        c.anchor_off = ao + suboff;
                                                        c.words = subn;
                                                        func = enclosing_symbol(
                                                            &inputs[bi],
                                                            bo + suboff);
                                                        c.function = func;
                                                        if (removable) {
                                                                c.save = subn;
                                                                c.one_jrst = 0;
                                                                raw_zero += subn;
                                                        } else if (
                                                            jump_foldable_block(
                                                            &inputs[bi],
                                                            bo + suboff, subn)) {
                                                                if (!name_list_has(
                                                                    cold, func)) {
                                                                        rejected_hot++;
                                                                        continue;
                                                                }
                                                                c.save = subn - 1ULL;
                                                                c.one_jrst = 1;
                                                                raw_cold += c.save;
                                                        } else {
                                                                rejected_shape++;
                                                                continue;
                                                        }
                                                        if (cross_candidate_add(
                                                            &cand, &cand_count,
                                                            &cand_cap, &c) != 0) {
                                                                free(cand);
                                                                return 1;
                                                        }
                                                }
                                        }
                                }
                        }
                }
        }

        qsort(cand, (size_t)cand_count, sizeof(*cand), cross_candidate_cmp);
        printf("ELIGIBLE CANDIDATES:\n");
        {
                p10_ulong i;
                for (i = 0ULL; i < cand_count; i++) {
                        const struct cross_candidate *c = &cand[i];
                        printf("  %s %s+%06llo -> %s+%06llo : %llu WORDS; "
                            "SAVE=%llu",
                            c->one_jrst ? "JRST-COLD" : "ZERO     ",
                            inputs[c->donor].name, c->donor_off,
                            inputs[c->anchor].name, c->anchor_off,
                            c->words, c->save);
                        if (c->one_jrst)
                                printf("; COLD=%s", c->function);
                        putchar('\n');
                }
        }

        printf("\nSELECTED NON-OVERLAPPING DONOR PLAN:\n");
        {
                p10_ulong i = 0ULL;
                p10_ulong selected = 0ULL;
                p10_ulong saved = 0ULL;

                while (i < cand_count) {
                        p10_ulong j = i;
                        p10_ulong n;
                        p10_ulong *dp;
                        p10_long *prev;
                        unsigned char *take;
                        p10_ulong k;

                        while (j < cand_count &&
                            cand[j].donor == cand[i].donor)
                                j++;
                        n = j - i;
                        dp = (p10_ulong *)calloc((size_t)(n + 1ULL),
                            sizeof(*dp));
                        prev = (p10_long *)malloc((size_t)n * sizeof(*prev));
                        take = (unsigned char *)calloc((size_t)(n + 1ULL), 1U);
                        if (dp == NULL || prev == NULL || take == NULL) {
                                free(dp);
                                free(prev);
                                free(take);
                                free(cand);
                                return 1;
                        }
                        for (k = 0ULL; k < n; k++) {
                                p10_long p = (p10_long)k - 1LL;
                                while (p >= 0LL &&
                                    cand[i + (p10_ulong)p].donor_off +
                                    cand[i + (p10_ulong)p].words >
                                    cand[i + k].donor_off)
                                        p--;
                                prev[k] = p;
                                {
                                        p10_ulong yes = cand[i + k].save +
                                            dp[(p10_ulong)(p + 1LL)];
                                        p10_ulong no = dp[k];
                                        if (yes > no) {
                                                dp[k + 1ULL] = yes;
                                                take[k + 1ULL] = 1U;
                                        } else {
                                                dp[k + 1ULL] = no;
                                        }
                                }
                        }
                        k = n;
                        while (k != 0ULL) {
                                if (take[k]) {
                                        const struct cross_candidate *c =
                                            &cand[i + k - 1ULL];
                                        printf("  SELECT %s %s+%06llo -> "
                                            "%s+%06llo : SAVE=%llu",
                                            c->one_jrst ? "JRST-COLD" : "ZERO",
                                            inputs[c->donor].name, c->donor_off,
                                            inputs[c->anchor].name, c->anchor_off,
                                            c->save);
                                        if (c->one_jrst)
                                                printf("; COLD=%s", c->function);
                                        putchar('\n');
                                        saved += c->save;
                                        selected++;
                                        k = (p10_ulong)(prev[k - 1ULL] + 1LL);
                                } else {
                                        k--;
                                }
                        }
                        free(dp);
                        free(prev);
                        free(take);
                        i = j;
                }
                printf("CROSS-DOMAIN TOTAL: %llu FOLDS; %llu WORDS PROJECTED "
                    "PERMANENT SAVING\n", selected, saved);
        }
        printf("POLICY REJECTIONS: %llu ONE-JRST SUBRUNS NOT ON COLD LIST; "
            "%llu SUBRUNS NOT SAFE FOR ONE-JRST REPLACEMENT.\n",
            rejected_hot, rejected_shape);
        printf("RAW ELIGIBLE WORD-SCORE BEFORE OVERLAP: ZERO=%llu; "
            "JRST-COLD=%llu.\n", raw_zero, raw_cold);
        printf("ANALYSIS ONLY: NO CROSS-DOMAIN FOLD PLAN IS EMITTED.\n");
        free(cand);
        return 0;
}

static int
group_cmp(const void *av, const void *bv)
{
        const struct group *a = (const struct group *)av;
        const struct group *b = (const struct group *)bv;
        p10_ulong i, ar = 0ULL, br = 0ULL;
        p10_ulong asave, bsave;
        for (i = 0ULL; i < a->count; i++) ar += a->occ[i].removable != 0;
        for (i = 0ULL; i < b->count; i++) br += b->occ[i].removable != 0;
        if (ar >= a->count) ar = a->count - 1ULL;
        if (br >= b->count) br = b->count - 1ULL;
        asave = a->words * ar;
        bsave = b->words * br;

        if (asave < bsave)
                return 1;
        if (asave > bsave)
                return -1;
        if (a->ordinal < b->ordinal)
                return -1;
        return a->ordinal > b->ordinal;
}

/* Equal-length intervals: earliest finishing donor first maximizes the
 * number of disjoint donors for a fixed anchor. Keep object order stable. */
static int
occurrence_cmp(const void *av, const void *bv)
{
        const struct occurrence *a = av, *b = bv;
        if (a->input != b->input)
                return a->input < b->input ? -1 : 1;
        if (a->off != b->off)
                return a->off < b->off ? -1 : 1;
        return 0;
}

static int
occurrence_free(const struct occurrence *o,
    p10_ulong words, unsigned char **used)
{
        p10_ulong j;
        for (j = 0ULL; j < words; j++)
                if (used[o->input][o->off + j])
                        return 0;
        return 1;
}

static int
occurrence_overlap(const struct occurrence *a,
    const struct occurrence *b, p10_ulong words)
{
        return a->input == b->input &&
            (a->off <= b->off ? b->off - a->off : a->off - b->off) < words;
}

/* The candidate admission rules have already checked instruction and
 * relocation identity, address identity and implicit control-flow edges.
 * This function only selects a disjoint subset. When chosen is NULL,
 * calculate the score without allocating a temporary selection map. */
static p10_ulong
choose_donors(const struct group *g, p10_ulong anchor,
    unsigned char **used, unsigned char *chosen)
{
        p10_ulong i, count = 0ULL;
        const struct occurrence *last = NULL;
        for (i = 0ULL; i < g->count; i++) {
                const struct occurrence *o = &g->occ[i];
                if (i == anchor || !o->removable ||
                    !occurrence_free(o, g->words, used) ||
                    occurrence_overlap(o, &g->occ[anchor],
                        g->words) ||
                    (last != NULL && occurrence_overlap(o,
                        last, g->words)))
                        continue;
                if (chosen != NULL)
                        chosen[i] = 1U;
                last = o;
                count++;
        }
        return count;
}

static int
load_input(struct input *in, const char *name)
{
        FILE *f;
        p10_ulong i;

        memset(in, 0, sizeof(*in));
        in->name = name;
        f = fopen(name, "rb");
        if (f == NULL) {
                perror(name);
                return -1;
        }
        if (dobj_read(f, &in->obj) != 0) {
                fprintf(stderr, "p10fold: cannot read DOBJ1 object: %s\n",
                    name);
                fclose(f);
                return -1;
        }
        fclose(f);
#ifdef DOBJ_FORMAT_ADDR30
        if (in->obj.format == DOBJ_FORMAT_ADDR30) {
                fprintf(stderr, "p10fold: DOBJ2 is not supported yet: %s\n", name);
                return -1;
        }
        if (in->obj.format == DOBJ_FORMAT_WORD36) {
                fprintf(stderr, "p10fold: DOBJ3 is not supported yet: %s\n", name);
                return -1;
        }
#endif
        if (in->obj.text_words == 0ULL)
                return 0;
        in->reloc_at = (const struct dobj_reloc **)calloc(
            (size_t)(in->obj.text_words * 2ULL), sizeof(*in->reloc_at));
        if (in->reloc_at == NULL)
                return -1;
        for (i = 0ULL; i < in->obj.reloc_count; i++) {
                const struct dobj_reloc *r = &in->obj.relocs[i];

                int half;

                if (r->loc_sec != DOBJ_SEC_TEXT ||
                    r->offset >= in->obj.text_words)
                        continue;
                half = reloc_half(r->type);
                if (half < 0) {
                        fprintf(stderr,
                            "p10fold: unsupported TEXT relocation at %s+%06llo\n",
                            name, r->offset);
                        return -1;
                }
                if (in->reloc_at[r->offset * 2ULL +
                    (p10_ulong)half] != NULL) {
                        fprintf(stderr,
                            "p10fold: duplicate half relocation at %s+%06llo\n",
                            name, r->offset);
                        return -1;
                }
                in->reloc_at[r->offset * 2ULL + (p10_ulong)half] = r;
        }
        return 0;
}

static void
free_input(struct input *in)
{
        free(in->reloc_at);
        dobj_free(&in->obj);
}

int
main(int argc, char **argv)
{
        struct input *inputs;
        struct name_list anchor_names;
        struct name_list cold_names;
        struct removed_list removed;
        p10_ulong min_words = DEFAULT_MIN_WORDS;
        p10_ulong candidates = 0ULL;
        p10_ulong whole_words = 0ULL;
        p10_ulong zero_cost_candidates = 0ULL;
        p10_ulong one_jump_candidates = 0ULL;
        p10_ulong address_sensitive_candidates = 0ULL;
        struct group *groups = NULL;
        p10_ulong group_count = 0ULL;
        p10_ulong group_cap = 0ULL;
        int first = 1;
        const char *plan_name = NULL;
        const char *cold_name = NULL;
        const char *removed_name = NULL;
        int count;
        int donor_count;
        int anchor_count;
        int ai;
        int bi;

        memset(&anchor_names, 0, sizeof(anchor_names));
        memset(&cold_names, 0, sizeof(cold_names));
        memset(&removed, 0, sizeof(removed));

        while (first < argc && argv[first][0] == '-') {
                if (strcmp(argv[first], "-m") == 0 && first + 1 < argc) {
                        char *end;
                        min_words = strtoull(argv[first + 1], &end, 0);
                        if (*argv[first + 1] == '\0' || *end != '\0' ||
                            min_words < 1ULL) {
                                usage();
                                return 2;
                        }
                        first += 2;
                } else if (strcmp(argv[first], "-P") == 0 &&
                    first + 1 < argc) {
                        plan_name = argv[first + 1];
                        first += 2;
                } else if (strcmp(argv[first], "-a") == 0 &&
                    first + 1 < argc) {
                        if (name_list_add(&anchor_names,
                            argv[first + 1]) != 0) {
                                name_list_free(&anchor_names);
                                return 1;
                        }
                        first += 2;
                } else if (strcmp(argv[first], "-C") == 0 &&
                    first + 1 < argc) {
                        cold_name = argv[first + 1];
                        first += 2;
                } else if (strcmp(argv[first], "-x") == 0 &&
                    first + 1 < argc) {
                        removed_name = argv[first + 1];
                        first += 2;
                } else {
                        usage();
                        name_list_free(&anchor_names);
                        return 2;
                }
        }
        if (argc - first < 1) {
                usage();
                name_list_free(&anchor_names);
                return 2;
        }
        donor_count = argc - first;
        anchor_count = (int)anchor_names.count;
        if (anchor_count != 0 && plan_name != NULL) {
                fprintf(stderr,
                    "p10fold: -P is not supported in cross-domain analysis\n");
                name_list_free(&anchor_names);
                return 2;
        }
        if (anchor_count == 0 && (cold_name != NULL || removed_name != NULL)) {
                fprintf(stderr,
                    "p10fold: -C and -x require at least one -a anchor\n");
                name_list_free(&anchor_names);
                return 2;
        }
        if (cold_name != NULL && load_name_list(&cold_names, cold_name) != 0) {
                name_list_free(&anchor_names);
                name_list_free(&cold_names);
                return 1;
        }
        if (removed_name != NULL &&
            load_removed_plan(&removed, removed_name) != 0) {
                name_list_free(&anchor_names);
                name_list_free(&cold_names);
                removed_list_free(&removed);
                return 1;
        }
        count = anchor_count + donor_count;
        inputs = (struct input *)calloc((size_t)count, sizeof(*inputs));
        if (inputs == NULL) {
                name_list_free(&anchor_names);
                name_list_free(&cold_names);
                removed_list_free(&removed);
                return 1;
        }
        for (ai = 0; ai < anchor_count; ai++) {
                if (load_input(&inputs[ai], anchor_names.name[ai]) != 0) {
                        while (ai-- > 0)
                                free_input(&inputs[ai]);
                        free(inputs);
                        name_list_free(&anchor_names);
                        name_list_free(&cold_names);
                        removed_list_free(&removed);
                        return 1;
                }
        }
        for (ai = 0; ai < donor_count; ai++) {
                if (load_input(&inputs[anchor_count + ai],
                    argv[first + ai]) != 0) {
                        int j;
                        for (j = 0; j < anchor_count + ai; j++)
                                free_input(&inputs[j]);
                        free(inputs);
                        name_list_free(&anchor_names);
                        name_list_free(&cold_names);
                        removed_list_free(&removed);
                        return 1;
                }
        }
        if (anchor_count != 0) {
                int rc = cross_analyze(inputs, count, anchor_count, min_words,
                    &cold_names, &removed);
                for (ai = 0; ai < count; ai++)
                        free_input(&inputs[ai]);
                free(inputs);
                name_list_free(&anchor_names);
                name_list_free(&cold_names);
                removed_list_free(&removed);
                return rc;
        }

        name_list_free(&anchor_names);
        name_list_free(&cold_names);
        removed_list_free(&removed);

        printf("P10FOLD DOBJ1 DUPLICATE TEXT ANALYSIS\n");
        printf("MINIMUM RUN: %llu WORDS\n\n", min_words);
        for (ai = 0; ai < count; ai++) {
                p10_ulong ao;

                for (ao = 0ULL; ao + min_words <= inputs[ai].obj.text_words;
                    ao++) {
                        for (bi = ai; bi < count; bi++) {
                                p10_ulong bo;
                                p10_ulong start = bi == ai ? ao + 1ULL : 0ULL;

                                for (bo = start;
                                    bo + min_words <= inputs[bi].obj.text_words;
                                    bo++) {
                                        p10_ulong n;
                                        p10_ulong max;
                                        const char *as;
                                        const char *bs;
                                        int whole;

                                        if (!range_equal(&inputs[ai], ao,
                                            &inputs[bi], bo, min_words))
                                                continue;
                                        if (ao != 0ULL && bo != 0ULL &&
                                            range_equal(&inputs[ai], ao - 1ULL,
                                            &inputs[bi], bo - 1ULL,
                                            min_words + 1ULL))
                                                continue;
                                        max = inputs[ai].obj.text_words - ao;
                                        if (inputs[bi].obj.text_words - bo < max)
                                                max = inputs[bi].obj.text_words - bo;
                                        n = min_words;
                                        while (n < max &&
                                            range_equal(&inputs[ai], ao,
                                            &inputs[bi], bo, n + 1ULL))
                                                n++;
                                        as = symbol_at(&inputs[ai], ao);
                                        bs = symbol_at(&inputs[bi], bo);
                                        whole = as != NULL && bs != NULL &&
                                            next_symbol(&inputs[ai], ao) == ao + n &&
                                            next_symbol(&inputs[bi], bo) == bo + n;
                                        int zero_block;
                                        int ar;
                                        int br;
                                        const char *cost;
                                        p10_ulong pair_net;

                                        /*
                                         * A named entry may have observable
                                         * address identity.  It can anchor a
                                         * fold, but do not remove/alias it in
                                         * the strict zero-cost accounting.
                                         */
                                        ar = removable_block(
                                            &inputs[ai], ao, n);
                                        br = removable_block(
                                            &inputs[bi], bo, n);
                                        zero_block = ar || br;
                                        cost = zero_block ? "ZERO" :
                                            (whole ? "ADDRESS_ALIAS" :
                                            "ONE_JRST");
                                        pair_net = zero_block ? n :
                                            (whole ? 0ULL : n - 1ULL);
                                        printf("%s %s+%06llo%s%s%s <=> "
                                            "%s+%06llo%s%s%s : %llu WORDS; "
                                            "COST=%s; PAIR_NET=%llu\n",
                                            whole ? "WHOLE" :
                                            (zero_block ? "BLOCK" : "RUN  "),
                                            inputs[ai].name, ao,
                                            as ? " (" : "", as ? as : "",
                                            as ? ")" : "",
                                            inputs[bi].name, bo,
                                            bs ? " (" : "", bs ? bs : "",
                                            bs ? ")" : "", n,
                                            cost, pair_net);
                                        candidates++;
                                        if (zero_block) {
                                                whole_words += n;
                                                zero_cost_candidates++;
                                                if (add_zero_group(&groups,
                                                    &group_count, &group_cap,
                                                    inputs, ai, ao, ar,
                                                    bi, bo, br, n) != 0) {
                                                        fprintf(stderr,
                                                            "p10fold: out of memory\n");
                                                        return 1;
                                                }
                                        } else {
                                                if (whole)
                                                        address_sensitive_candidates++;
                                                else
                                                        one_jump_candidates++;
                                        }

                                        /*
                                         * The maximal duplicate run need not
                                         * itself be removable.  A shorter
                                         * aligned subrun may start/end on
                                         * legal transfer boundaries.  Add
                                         * those exact subruns to the fold
                                         * groups as well so the chosen
                                         * minimum length cannot hide a valid
                                         * zero-cost fold.
                                         */
                                        {
                                                p10_ulong suboff;
                                                for (suboff = 0ULL;
                                                    suboff + min_words <= n;
                                                    suboff++) {
                                                        p10_ulong subn;
                                                        for (subn = min_words;
                                                            suboff + subn <= n;
                                                            subn++) {
                                                                int sar, sbr;
                                                                if (suboff == 0ULL &&
                                                                    subn == n)
                                                                        continue;
                                                                if (!range_equal(
                                                                    &inputs[ai],
                                                                    ao + suboff,
                                                                    &inputs[bi],
                                                                    bo + suboff,
                                                                    subn))
                                                                        continue;
                                                                sar = removable_block(
                                                                    &inputs[ai],
                                                                    ao + suboff,
                                                                    subn);
                                                                sbr = removable_block(
                                                                    &inputs[bi],
                                                                    bo + suboff,
                                                                    subn);
                                                                if (!sar && !sbr)
                                                                        continue;
                                                                if (add_zero_group(
                                                                    &groups,
                                                                    &group_count,
                                                                    &group_cap,
                                                                    inputs, ai,
                                                                    ao + suboff,
                                                                    sar, bi,
                                                                    bo + suboff,
                                                                    sbr, subn) != 0) {
                                                                        fprintf(stderr,
                                                                            "p10fold: out of memory\n");
                                                                        return 1;
                                                                }
                                                        }
                                                }
                                        }
                                }
                        }
                }
        }
        printf("\nSUMMARY: %llu CANDIDATES; %llu ZERO-COST CANDIDATE WORDS\n",
            candidates, whole_words);
        printf("COST CLASSES: %llu ZERO-EXECUTION-COST; "
            "%llu ADDRESS-SENSITIVE WHOLE ENTRIES; "
            "%llu REQUIRE ONE EXTRA JRST PER FOLDED OCCURRENCE.\n",
            zero_cost_candidates, address_sensitive_candidates,
            one_jump_candidates);
        printf("RUNS MAY OVERLAP; RUN LENGTHS ARE NOT ADDITIVE SAVINGS.\n");
        printf("PAIR_NET ASSUMES ONE DUPLICATE COPY IS REPLACED; "
            "IT IS NOT AN ADDITIVE TOTAL.\n");
        if (group_count != 0ULL) {
                unsigned char **used;
                p10_ulong accepted = 0ULL;
                p10_ulong saved = 0ULL;
                p10_ulong gi;
                FILE *plan = NULL;

                if (plan_name != NULL) {
                        plan = fopen(plan_name, "w");
                        if (plan == NULL) {
                                perror(plan_name);
                                return 1;
                        }
                        if (fprintf(plan, "P10FOLD1\n") < 0) {
                                fclose(plan);
                                remove(plan_name);
                                return 1;
                        }
                }

                used = (unsigned char **)calloc((size_t)count, sizeof(*used));
                if (used == NULL)
                        return 1;
                for (ai = 0; ai < count; ai++) {
                        used[ai] = (unsigned char *)calloc(
                            (size_t)inputs[ai].obj.text_words, 1U);
                        if (used[ai] == NULL)
                                return 1;
                }
                qsort(groups, (size_t)group_count, sizeof(*groups), group_cmp);
                printf("\nZERO-COST EQUIVALENCE GROUPS "
                    "(GREEDY NON-OVERLAPPING):\n");
                for (gi = 0ULL; gi < group_count; gi++) {
                        struct group *g = &groups[gi];
                        p10_ulong oi;
                        p10_ulong group_saved;
                        p10_ulong anchor = ~0ULL;
                        p10_ulong best = 0ULL;
                        unsigned char *chosen;

                        qsort(g->occ, (size_t)g->count, sizeof(*g->occ),
                            occurrence_cmp);
                        for (oi = 0ULL; oi < g->count; oi++) {
                                p10_ulong n;
                                if (!occurrence_free(&g->occ[oi],
                                    g->words, used))
                                        continue;
                                n = choose_donors(g, oi, used,
                                    NULL);
                                if (n > best || (n != 0ULL && n == best &&
                                    g->occ[anchor].removable &&
                                    !g->occ[oi].removable)) {
                                        best = n;
                                        anchor = oi;
                                }
                        }
                        if (best == 0ULL)
                                continue;
                        chosen = calloc((size_t)g->count, 1U);
                        if (chosen == NULL)
                                return 1;
                        choose_donors(g, anchor, used, chosen);
                        chosen[anchor] = 1U;
                        group_saved = g->words * best;
                        printf("GROUP %llu: %llu WORDS x %llu COPIES; SAVE %llu\n",
                            accepted + 1ULL, g->words, best + 1ULL,
                            group_saved);
                        for (oi = 0ULL; oi < g->count; oi++) {
                                p10_ulong j;
                                struct occurrence *o = &g->occ[oi];
                                const char *s;
                                if (!chosen[oi])
                                        continue;
                                s = symbol_at(&inputs[o->input], o->off);
                                printf("  %s %s+%06llo%s%s%s\n",
                                    oi == anchor ? "ANCHOR" : "DONOR ",
                                    inputs[o->input].name, o->off,
                                    s ? " (" : "", s ? s : "",
                                    s ? ")" : "");
                                if (plan != NULL && oi != anchor &&
                                    fprintf(plan,
                                    "FOLD\t%s\t%llo\t%s\t%llo\t%llo\n",
                                    inputs[o->input].name, o->off,
                                    inputs[g->occ[anchor].input].name,
                                    g->occ[anchor].off, g->words) < 0) {
                                        free(chosen);
                                        fclose(plan);
                                        remove(plan_name);
                                        return 1;
                                }
                                for (j = 0ULL; j < g->words; j++)
                                        used[o->input][o->off + j] = 1U;
                        }
                        free(chosen);
                        saved += group_saved;
                        accepted++;
                }
                printf("ZERO-COST NON-OVERLAPPING TOTAL: %llu GROUPS; "
                    "%llu WORDS SAVED\n", accepted, saved);
                if (plan != NULL && fclose(plan) != 0) {
                        remove(plan_name);
                        return 1;
                }
                for (ai = 0; ai < count; ai++)
                        free(used[ai]);
                free(used);
        } else if (plan_name != NULL) {
                FILE *plan = fopen(plan_name, "w");
                if (plan == NULL) {
                        perror(plan_name);
                        return 1;
                }
                if (fprintf(plan, "P10FOLD1\n") < 0 || fclose(plan) != 0) {
                        remove(plan_name);
                        return 1;
                }
        }
        for (ai = 0; ai < (int)group_count; ai++)
                free(groups[ai].occ);
        free(groups);
        for (ai = 0; ai < count; ai++)
                free_input(&inputs[ai]);
        free(inputs);
        return 0;
}
