/* Optional object and explicit TEXT-region reachability, before layout.
 *
 * The input contract is ordinary relocatable DXR objects. Inter-object
 * dependencies must be symbolic relocations, or explicitly rooted by
 * --keep-symbol (overlay imports, externally published entry points,
 * and other non-relocation references). No instruction decoding is
 * used to infer function boundaries or hidden dependencies. Ordinary
 * objects are atomic; unlisted TEXT and all DATA/BSS remain opaque.
 */
static p10_ulong strip_region_at(const struct dobj_object *o, p10_ulong off)
{
    p10_ulong lo = 0ULL, hi = o->region_count;
    while (lo < hi) {
        p10_ulong mid = lo + (hi - lo) / 2ULL;
        const struct dobj_region *r = &o->regions[mid];
        if (off < r->start)
            hi = mid;
        else if (off - r->start >= r->words)
            lo = mid + 1ULL;
        else
            return mid;
    }
    return o->region_count;
}

/* Mark opaque contents on first use, then individual TEXT regions.
 * A fresh region requeues its object for dependency discovery. */
static int strip_mark_location(struct linker *l, int oi, int sec,
                               p10_ulong off, int all)
{
    struct link_object *o = &l->objects[oi];
    p10_ulong ri;
    if (!o->gc_state) {
        if (o->obj.region_count) {
            o->gc_regions = calloc((size_t)o->obj.region_count, 1U);
            if (!o->gc_regions)
                return -1;
        }
        o->gc_state = 1;
    }
    if (all) {
        for (ri = 0ULL; ri < o->obj.region_count; ++ri)
            if (!o->gc_regions[ri]) {
                o->gc_regions[ri] = 1;
                o->gc_state = 1;
            }
    } else if (sec == DOBJ_SEC_TEXT) {
        ri = strip_region_at(&o->obj, off);
        if (ri < o->obj.region_count && !o->gc_regions[ri]) {
            o->gc_regions[ri] = 1;
            o->gc_state = 1;
        }
    }
    return 0;
}

static int strip_mark_definition(struct linker *l, int di, int all)
{
    const struct global_def *d = &l->defs[di];
    const struct dobj_object *o = &l->objects[d->object_index].obj;
    const struct dobj_symbol *s = &o->symbols[d->symbol_index];
    /* A nonzero named addend can cross a region boundary. Preserve the
     * provider's original TEXT layout unless the reference is exact. */
    return strip_mark_location(l, d->object_index, s->sec, s->value.rh,
        s->sec == DOBJ_SEC_TEXT && (all || s->value.rh >= o->text_words));
}

static int strip_mark_symbol(struct linker *l, const char *name, int all)
{
    int di, rc;
    di = find_def(l, name);
    if (di < 0) {
        rc = try_extract(l, name);
        if (rc < 0)
            return -1;
        if (rc > 0) {
            int oi;
            if (rebuild_defs(l) != 0)
                return -1;
            /* A newly extracted member may replace a weak definition.
             * Revisit earlier live references under the new bindings. */
            for (oi = 0; oi < l->object_count; ++oi)
                if (l->objects[oi].gc_state)
                    l->objects[oi].gc_state = 1;
            di = find_def(l, name);
        }
        if (di < 0) {
            fprintf(stderr, "dlink: required symbol not found: %s\n", name);
            return -1;
        }
    }
    return strip_mark_definition(l, di, all);
}

static int strip_live_site(const struct link_object *o,
                           const struct dobj_reloc *r)
{
    p10_ulong ri;
    if (r->loc_sec != DOBJ_SEC_TEXT)
        return 1;
    ri = strip_region_at(&o->obj, r->offset);
    return ri == o->obj.region_count || o->gc_regions[ri];
}

static int strip_named_reloc(const struct dobj_reloc *r)
{
    return r->type == DOBJ_RELOC_SYMBOL_RH18 ||
           r->type == DOBJ_RELOC_SYMBOL_LH18 ||
           (r->type == DOBJ_RELOC_WORD36 && r->target_sec == DOBJ_SEC_ABS);
}

/* An overlay is linked separately against the resident symbol map.
 * Retain its real imports, but do not include any of its words. */
static int strip_mark_imports(struct linker *l, const char *path)
{
    FILE *f;
    struct dobj_object o;
    p10_ulong ri;
    int rc = -1;
    f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return -1;
    }
    if (dobj_read(f, &o) != 0) {
        fclose(f);
        fprintf(stderr, "dlink: invalid --keep-imports object: %s\n", path);
        return -1;
    }
    fclose(f);
    if (o.format == DOBJ_FORMAT_ADDR30)
        goto done;
    for (ri = 0ULL; ri < o.reloc_count; ++ri) {
        const struct dobj_reloc *r = &o.relocs[ri];
        if (!strip_named_reloc(r)) continue;
        if (!r->symbol || r->symbol > o.symbol_count) goto done;
        if (o.symbols[r->symbol - 1ULL].kind == DOBJ_SYM_UNDEF &&
            strip_mark_symbol(l, o.symbols[r->symbol - 1ULL].name,
                              !dobj_word_is_zero(r->addend)) != 0)
            goto done;
    }
    if (o.entry_symbol && o.symbols[o.entry_symbol - 1ULL].kind == DOBJ_SYM_UNDEF &&
        strip_mark_symbol(l, o.symbols[o.entry_symbol - 1ULL].name, 0) != 0)
        goto done;
    rc = 0;
done:
    dobj_free(&o);
    return rc;
}

static int strip_mark_objects(struct linker *l,
                                 const char **keep, int keep_count,
                                 const char **imports, int import_count)
{
    int oi, roots, scanned, explicit_count;
    if (rebuild_defs(l) != 0)
        return -1;
    /* Preserve entry selection/order, and all explicit entry objects.
     * DAIMOS CRT0 uses the implicit origin, so in the absence of an
     * explicit .entry the first stored TEXT object is the root. */
    explicit_count = l->object_count;
    roots = 0;
    for (oi = 0; oi < explicit_count; ++oi) {
        struct dobj_object *o = &l->objects[oi].obj;
        if (!o->entry_symbol)
            continue;
        if (o->entry_symbol > o->symbol_count)
            return -1;
        if (strip_mark_location(l, oi, DOBJ_SEC_ABS, 0ULL, 0) != 0)
            return -1;
        ++roots;
        if (strip_mark_symbol(l,
                o->symbols[o->entry_symbol - 1ULL].name, 0) != 0)
            return -1;
    }
    if (!roots) {
        for (oi = 0; oi < explicit_count; ++oi)
            if (l->objects[oi].obj.text_words) {
                if (strip_mark_location(l, oi, DOBJ_SEC_TEXT, 0ULL, 0) != 0)
                    return -1;
                break;
            }
        if (oi == explicit_count) {
            fprintf(stderr, "dlink: --strip-unused needs an entry or initial TEXT\n");
            return -1;
        }
    }
    do {
        scanned = 0;
        /* Root names can also change provider after archive extraction. */
        for (oi = 0; oi < explicit_count; ++oi) {
            struct dobj_object *o = &l->objects[oi].obj;
            if (o->entry_symbol && strip_mark_symbol(l,
                    o->symbols[o->entry_symbol - 1ULL].name, 0) != 0)
                return -1;
        }
        for (oi = 0; oi < keep_count; ++oi)
            if (strip_mark_symbol(l, keep[oi], 0) != 0)
                return -1;
        for (oi = 0; oi < import_count; ++oi)
            if (strip_mark_imports(l, imports[oi]) != 0)
                return -1;
        for (oi = 0; oi < l->object_count; ++oi) {
            struct dobj_object o;
            p10_ulong ri;
            if (l->objects[oi].gc_state != 1)
                continue;
            l->objects[oi].gc_state = 2;
            scanned = 1;
            /* Copy the descriptor: archive extraction can move the
             * object array. Its separately allocated tables stay valid. */
            o = l->objects[oi].obj;
            for (ri = 0ULL; ri < o.reloc_count; ++ri) {
                const struct dobj_reloc *r = &o.relocs[ri];
                const char *name;
                if (!strip_live_site(&l->objects[oi], r))
                    continue;
                if ((r->type == DOBJ_RELOC_LOCAL_RH18 ||
                     r->type == DOBJ_RELOC_LOCAL_LH18) &&
                    r->target_sec == DOBJ_SEC_TEXT && o.region_count) {
                    p10_long add;
                    if (dobj_word_addend18(r->addend, &add) != 0 ||
                        strip_mark_location(l, oi, DOBJ_SEC_TEXT,
                            add < 0LL ? 0ULL : (p10_ulong)add,
                            add < 0LL || (p10_ulong)add >= o.text_words) != 0)
                        return -1;
                }
                if (r->type == DOBJ_RELOC_WORD36 &&
                    r->target_sec == DOBJ_SEC_TEXT && o.region_count &&
                    strip_mark_location(l, oi, DOBJ_SEC_TEXT, r->symbol,
                        r->symbol >= o.text_words ||
                        !dobj_word_is_zero(r->addend)) != 0)
                    return -1;
                if (!strip_named_reloc(r))
                    continue;
                if (!r->symbol || r->symbol > o.symbol_count)
                    return -1;
                name = o.symbols[r->symbol - 1ULL].name;
                /* A direct UUO call is replaced by apply_relocs. Any
                 * other reference to the same veneer retains it. */
                if (l->daimos_uuo_relax && daimos_uuo_veneer(name) &&
                    direct_pushj17_reloc(&o, r, name))
                    continue;
                if (DOBJ_SYMBOL_WEAK(o.symbols[r->symbol - 1ULL].kind))
                    continue; /* Optional references never extract archives. */
                if (strip_mark_symbol(l, name, !dobj_word_is_zero(r->addend)) != 0)
                    return -1;
            }
        }
        /* Rescan weak references after strong references have extracted
         * archive members. Preserve the currently selected definition. */
        for (oi = 0; oi < l->object_count; ++oi) {
            const struct dobj_object *o = &l->objects[oi].obj;
            p10_ulong ri;
            if (l->objects[oi].gc_state == 0) continue;
            for (ri = 0ULL; ri < o->reloc_count; ++ri) {
                const struct dobj_reloc *r = &o->relocs[ri];
                int di;
                if (!strip_named_reloc(r) || !strip_live_site(&l->objects[oi], r) ||
                    !r->symbol || r->symbol > o->symbol_count ||
                    !DOBJ_SYMBOL_WEAK(o->symbols[r->symbol - 1ULL].kind)) continue;
                di = find_def(l, o->symbols[r->symbol - 1ULL].name);
                if (di < 0) continue;
                if (strip_mark_definition(l, di, !dobj_word_is_zero(r->addend)) != 0)
                    return -1;
                if (l->objects[l->defs[di].object_index].gc_state == 1)
                    scanned = 1;
            }
        }
    } while (scanned);
    /* Do not silently substitute an archive entry for an implicit CRT0
     * origin. Such a link needs an explicit entry in the input list. */
    if (!roots)
        for (oi = explicit_count; oi < l->object_count; ++oi)
            if (l->objects[oi].obj.entry_symbol) {
                fprintf(stderr, "dlink: archive entry requires explicit input .entry for --strip-unused\n");
                return -1;
            }
    return 0;
}

static int strip_discard_objects(struct linker *l)
{
    int *remap;
    int oi, n, fi, nf, dropped;
    p10_ulong tw, dw, bw;
    remap = (int *)malloc((size_t)l->object_count * sizeof(*remap));
    if (!remap)
        return -1;
    n = dropped = 0;
    tw = dw = bw = 0ULL;
    for (oi = 0; oi < l->object_count; ++oi) {
        struct link_object *o = &l->objects[oi];
        if (o->gc_state) {
            remap[oi] = n;
            if (n != oi)
                l->objects[n] = *o;
            ++n;
        } else {
            remap[oi] = -1;
            ++dropped;
            tw += o->obj.text_words;
            dw += o->obj.data_words;
            bw += o->obj.bss_words;
            fprintf(stderr, "dlink: discard %s: TEXT %llu DATA %llu BSS %llu\n",
                    o->source_name ? o->source_name : "archive member",
                    o->obj.text_words, o->obj.data_words, o->obj.bss_words);
            dobj_free(&o->obj);
            free(o->source_name);
        }
    }
    l->object_count = n;
    /* If a fold's anchor disappeared, leave the original donor words
     * intact. If the donor disappeared, no fold is needed. Retained
     * rules were already validated against the original input objects. */
    nf = 0;
    for (fi = 0; fi < l->fold_count; ++fi) {
        struct fold_rule r = l->folds[fi];
        r.donor_object = remap[r.donor_object];
        r.anchor_object = remap[r.anchor_object];
        if (r.donor_object >= 0 && r.anchor_object >= 0)
            l->folds[nf++] = r;
    }
    l->fold_count = nf;
    free(remap);
    fprintf(stderr, "dlink: stripped %d objects, TEXT %llu DATA %llu BSS %llu words (before folding)\n",
            dropped, tw, dw, bw);
    return rebuild_defs(l);
}

/* Drop unused regions, their relocation sites and their definitions.
 * Keep original offsets until the shared TEXT layout builds its map.
 * Do not turn removed words into aliases of the following live word. */
static int strip_discard_regions(struct linker *l)
{
    int oi, fi, nf;
    p10_ulong dropped = 0ULL, words = 0ULL;
    for (oi = 0; oi < l->object_count; ++oi) {
        struct link_object *lo = &l->objects[oi];
        struct dobj_object *o = &lo->obj;
        p10_ulong ri, si, n;
        for (ri = 0ULL; ri < o->region_count; ++ri) {
            const struct dobj_region *r = &o->regions[ri];
            if (lo->gc_regions[ri])
                continue;
            if (!lo->text_keep) {
                lo->text_keep = malloc((size_t)o->text_words);
                if (!lo->text_keep)
                    return -1;
                memset(lo->text_keep, 1, (size_t)o->text_words);
            }
            memset(lo->text_keep + r->start, 0, (size_t)r->words);
            ++dropped;
            words += r->words;
        }
        if (!lo->text_keep)
            continue;
        n = 0ULL;
        for (ri = 0ULL; ri < o->reloc_count; ++ri)
            if (strip_live_site(lo, &o->relocs[ri]))
                o->relocs[n++] = o->relocs[ri];
        o->reloc_count = n;
        for (si = 0ULL; si < o->symbol_count; ++si) {
            struct dobj_symbol *s = &o->symbols[si];
            if (DOBJ_SYMBOL_DEFINED(s->kind) && s->sec == DOBJ_SEC_TEXT &&
                s->value.rh < o->text_words && !lo->text_keep[s->value.rh]) {
                s->kind = DOBJ_SYMBOL_WEAK(s->kind) ? DOBJ_SYM_WEAK_UNDEF : DOBJ_SYM_UNDEF;
                s->sec = DOBJ_SEC_ABS;
                s->value = dobj_word_halves(0ULL, 0ULL);
            }
        }
    }
    /* A fold is optional. If either original range intersects a removed
     * region, retain any remaining donor words without applying it. */
    nf = 0;
    for (fi = 0; fi < l->fold_count; ++fi) {
        struct fold_rule r = l->folds[fi];
        const unsigned char *d = l->objects[r.donor_object].text_keep;
        const unsigned char *a = l->objects[r.anchor_object].text_keep;
        p10_ulong k;
        for (k = 0ULL; k < r.words; ++k)
            if ((d && !d[r.donor_off + k]) || (a && !a[r.anchor_off + k]))
                break;
        if (k == r.words)
            l->folds[nf++] = r;
    }
    l->fold_count = nf;
    if (dropped)
        fprintf(stderr, "dlink: stripped %llu TEXT regions, %llu words\n", dropped, words);
    return rebuild_defs(l);
}
