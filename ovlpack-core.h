#ifndef OVLPACK_CORE_H
#define OVLPACK_CORE_H

/* Shared fixed-window DOVL packing contract. The file adapter operates
 * on complete 36-bit words, independent of the host file representation.
 * A non-null returned string describes failure; callers own files. */
#ifdef OVLPACK_NATIVE
typedef int ovl_file;
#else
#include <stdio.h>
typedef FILE *ovl_file;
#endif

#include "ovlhash.h"

typedef unsigned long word;
#define MASK 0777777777777UL
#define HALF 0777777UL
#define MAGIC 0445766540000UL
#define DXR 0447062UL
#define ORIGIN 020UL
#define MAX_COUNT 16U
#define HEADER 4U
#define RECORD 4U
#define MANIFEST (HEADER+MAX_COUNT*RECORD)
#define OVL_IO_WORDS 64U

struct layout {
    word image, bss, text, stack, extent, base, manifest, words, entry;
};

/* Return zero on success, including exact EOF for ovl_end. */
int ovl_read(ovl_file f, word *dst, unsigned int n);
int ovl_write(ovl_file f, const word *src, unsigned int n);
int ovl_seek(ovl_file f, word n);
int ovl_end(ovl_file f);

const char *ovl_dxr_layout(ovl_file f, int resident, struct layout *l,
    word *checksum);
const char *ovl_resident_layout(struct layout *l, word origin, word mark,
    word base, word cap, unsigned int count, int dynamic);
const char *ovl_directory(word *manifest, const unsigned int *order,
    unsigned int count, word base, word cap);
void ovl_hash_word(struct ovlhash *s, word v);
const char *ovl_emit_payload(ovl_file in, ovl_file out, const word *record,
    struct ovlhash *sha);
const char *ovl_bundle_header(ovl_file f, word *manifest);
const char *ovl_verify_payloads(ovl_file f, word *manifest,
    const unsigned int *order, const word *limits);
const char *ovl_verify_relink(ovl_file a, ovl_file b,
    const struct layout *l, const word *manifest);
#endif
