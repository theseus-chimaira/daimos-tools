/* Optional whole-object reachability, before layout/relocation.
 *
 * The input contract is ordinary relocatable DXR objects. Inter-object
 * dependencies must be symbolic relocations, or explicitly rooted by
 * --keep-symbol (overlay imports, externally published entry points,
 * and other non-relocation references). No instruction decoding is
 * used to infer which ordinary functions/data are live. Every word in
 * a retained object is kept except for independently proven folds.
 */
static int strip_mark_symbol(struct linker *l, const char *name)
{
    int di, rc;
    di = find_def(l, name);
    if (di < 0) {
        rc = try_extract(l, name);
        if (rc < 0)
            return -1;
        if (rc > 0) {
            if (rebuild_defs(l) != 0)
                return -1;
            di = find_def(l, name);
        }
        if (di < 0) {
            fprintf(stderr, "dlink: required symbol not found: %s\n", name);
            return -1;
        }
    }
    if (!l->objects[l->defs[di].object_index].gc_state)
        l->objects[l->defs[di].object_index].gc_state = 1;
    return 0;
}

/* An overlay is linked separately against the resident symbol map.
 * Retain its real imports, but do not include any of its words. */
static int strip_mark_imports(struct linker *l, const char *path)
{
    FILE *f;
    struct dobj_object o;
    unsigned long si;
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
    for (si = 0UL; si < o.symbol_count; ++si)
        if (o.symbols[si].kind == DOBJ_SYM_UNDEF &&
            (symbol_has_relocation(&o, si) || o.entry_symbol == si + 1UL) &&
            strip_mark_symbol(l, o.symbols[si].name) != 0)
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
        l->objects[oi].gc_state = 1;
        ++roots;
        if (strip_mark_symbol(l,
                o->symbols[o->entry_symbol - 1UL].name) != 0)
            return -1;
    }
    if (!roots) {
        for (oi = 0; oi < explicit_count; ++oi)
            if (l->objects[oi].obj.text_words) {
                l->objects[oi].gc_state = 1;
                break;
            }
        if (oi == explicit_count) {
            fprintf(stderr, "dlink: --strip-unused needs an entry or initial TEXT\n");
            return -1;
        }
    }
    for (oi = 0; oi < keep_count; ++oi)
        if (strip_mark_symbol(l, keep[oi]) != 0)
            return -1;
    for (oi = 0; oi < import_count; ++oi)
        if (strip_mark_imports(l, imports[oi]) != 0)
            return -1;
    do {
        scanned = 0;
        for (oi = 0; oi < l->object_count; ++oi) {
            struct dobj_object o;
            unsigned long ri;
            if (l->objects[oi].gc_state != 1)
                continue;
            l->objects[oi].gc_state = 2;
            scanned = 1;
            /* Copy the descriptor: archive extraction can move the
             * object array. Its separately allocated tables stay valid. */
            o = l->objects[oi].obj;
            for (ri = 0UL; ri < o.reloc_count; ++ri) {
                const struct dobj_reloc *r = &o.relocs[ri];
                const char *name;
                if (r->type != DOBJ_RELOC_SYMBOL_RH18 &&
                    r->type != DOBJ_RELOC_SYMBOL_LH18 &&
                    !(r->type == DOBJ_RELOC_WORD36 &&
                      r->target_sec == DOBJ_SEC_ABS))
                    continue;
                if (!r->symbol || r->symbol > o.symbol_count)
                    return -1;
                name = o.symbols[r->symbol - 1UL].name;
                /* A direct UUO call is replaced by apply_relocs. Any
                 * other reference to the same veneer retains it. */
                if (l->daimos_uuo_relax && daimos_uuo_veneer(name) &&
                    direct_pushj17_reloc(&o, r, name))
                    continue;
                if (DOBJ_SYMBOL_WEAK(o.symbols[r->symbol - 1UL].kind))
                    continue; /* Optional references never extract archives. */
                if (strip_mark_symbol(l, name) != 0)
                    return -1;
            }
        }
        /* Rescan weak references after strong references have extracted
         * archive members. Preserve the currently selected definition. */
        for (oi = 0; oi < l->object_count; ++oi) {
            const struct dobj_object *o = &l->objects[oi].obj;
            unsigned long si;
            if (l->objects[oi].gc_state == 0) continue;
            for (si = 0UL; si < o->symbol_count; ++si) {
                int di, provider;
                if (!DOBJ_SYMBOL_WEAK(o->symbols[si].kind) ||
                    !symbol_has_relocation(o, si)) continue;
                di = find_def(l, o->symbols[si].name);
                if (di < 0) continue;
                provider = l->defs[di].object_index;
                if (!l->objects[provider].gc_state) {
                    l->objects[provider].gc_state = 1;
                    scanned = 1;
                }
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
    unsigned long tw, dw, bw;
    remap = (int *)malloc((size_t)l->object_count * sizeof(*remap));
    if (!remap)
        return -1;
    n = dropped = 0;
    tw = dw = bw = 0UL;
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
            fprintf(stderr, "dlink: discard %s: TEXT %lu DATA %lu BSS %lu\n",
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
    fprintf(stderr, "dlink: stripped %d objects, TEXT %lu DATA %lu BSS %lu words (before folding)\n",
            dropped, tw, dw, bw);
    return rebuild_defs(l);
}
