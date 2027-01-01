#ifndef PDP10_DOBJ_H
#define PDP10_DOBJ_H

#include <stdio.h>
#include "p10-host.h"

#define DOBJ_SEC_ABS  0
#define DOBJ_SEC_TEXT 1
#define DOBJ_SEC_DATA 2
#define DOBJ_SEC_BSS  3
/* Symbol RH18 relocation only: clear the entire pointer if weak is absent. */
#define DOBJ_SEC_WEAK_PTR 4

#define DOBJ_SYM_DEF   1
#define DOBJ_SYM_UNDEF 2
#define DOBJ_SYM_WEAK_DEF 3
#define DOBJ_SYM_WEAK_UNDEF 4
#define DOBJ_SYMBOL_DEFINED(k) ((k) == DOBJ_SYM_DEF || (k) == DOBJ_SYM_WEAK_DEF)
#define DOBJ_SYMBOL_WEAK(k) ((k) == DOBJ_SYM_WEAK_DEF || (k) == DOBJ_SYM_WEAK_UNDEF)

#define DOBJ_RELOC_LOCAL_RH18  1
#define DOBJ_RELOC_SYMBOL_RH18 2
#define DOBJ_RELOC_LOCAL_LH18  3
#define DOBJ_RELOC_SYMBOL_LH18 4
/* DOBJ2 only: retain the upper six bits and relocate a 30-bit address. */
#define DOBJ_RELOC_LOCAL_ADDR30 5
#define DOBJ_RELOC_SYMBOL_ADDR30 6
#define DOBJ_FORMAT_ADDR30 2
#define DOBJ_ADDR30_MASK 07777777777ULL
/* DOBJ3 only: replace a word with anchor + addend modulo 2^36. */
#define DOBJ_RELOC_WORD36 7
#define DOBJ_FORMAT_WORD36 3

#define DOBJ_NAME_MAX 63

struct dobj_word {
    p10_ulong lh;
    p10_ulong rh;
};

struct dobj_symbol {
    char name[DOBJ_NAME_MAX + 1];
    int kind;
    int sec;
    struct dobj_word value;
};

struct dobj_reloc {
    int loc_sec;
    int type;
    int target_sec;
    p10_ulong offset;
    /* WORD36: symbol index for ABS, section anchor offset otherwise. */
    p10_ulong symbol;
    struct dobj_word addend;
};

/* Explicitly discardable, independently movable TEXT intervals.
 * Unlisted words are opaque and retained with their object. */
struct dobj_region {
    p10_ulong start;
    p10_ulong words;
};

/* A-suffixed DOBJ variants carry integer ABI in header word 3 RH. */
#define DOBJ_ABI_UNSPECIFIED 0
#define DOBJ_ABI_NATIVE71 71
#define DOBJ_ABI_RAW72 72

struct dobj_object {
    int integer_abi;
    int format; /* 0: DOBJ1; 2: DOBJ2; 3: DOBJ3 */
    p10_ulong text_words;
    p10_ulong data_words;
    p10_ulong bss_words;
    p10_ulong symbol_count;
    p10_ulong reloc_count;
    p10_ulong entry_symbol;
    struct dobj_word *text;
    struct dobj_word *data;
    struct dobj_symbol *symbols;
    struct dobj_reloc *relocs;
    p10_ulong region_count;
    struct dobj_region *regions;
};

struct dobj_archive_index {
    char name[DOBJ_NAME_MAX + 1];
    p10_ulong member_offset;
};

struct dobj_archive {
    FILE *file;
    p10_ulong index_count;
    p10_ulong member_count;
    p10_ulong member_base;
    struct dobj_archive_index *index;
};

void dobj_word_zero(struct dobj_word *w);
struct dobj_word dobj_word_halves(p10_ulong lh, p10_ulong rh);
int dobj_word_is_zero(struct dobj_word w);
int dobj_word_addend18(struct dobj_word w, p10_long *value);
int dobj_word_addend30(struct dobj_word w, p10_long *value);

int dobj_read_word(FILE *f, struct dobj_word *w);
int dobj_write_word(FILE *f, struct dobj_word w);
int dobj_read(FILE *f, struct dobj_object *obj);
int dobj_write(FILE *f, const struct dobj_object *obj);
void dobj_free(struct dobj_object *obj);
int dobj_is_object(FILE *f);

int dobj_archive_open(FILE *f, struct dobj_archive *ar);
void dobj_archive_close(struct dobj_archive *ar);
int dobj_archive_find(const struct dobj_archive *ar, const char *name,
                      p10_ulong *member_offset);
int dobj_archive_read_member(const struct dobj_archive *ar,
                             p10_ulong member_offset,
                             struct dobj_object *obj);
int dobj_is_archive(FILE *f);
int dobj_archive_write(FILE *out, struct dobj_object *objects,
                       p10_ulong count);

#endif
