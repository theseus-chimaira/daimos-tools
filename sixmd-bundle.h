#ifndef DAIMOS_SIXMD_BUNDLE_H
#define DAIMOS_SIXMD_BUNDLE_H
#include "sixmd-desc.h"

/* One read-only name index, then packed descriptors. No executable binding.
 * Header LH SIXBIT SCB; RH version4/count14. Each sorted entry is a
 * zero-padded 24-character SIXBIT key and a length,,absolute word offset.
 * The file has at most 18-bit length. No resident index or heap allocation. */
#define SCB_MAGIC 0634342UL
#define SCB_VERSION 1U
#define SCB_NAME_WORDS 4U
#define SCB_NAME_CHARS 24U
#define SCB_ENTRY_WORDS 5U
#define SCB_COUNT_MASK 037777U
#define SCB_FILE_MAX 0777777UL
#define SCB_HEADER(n) (((sixmd_word)SCB_MAGIC << 18) | \
    ((sixmd_word)SCB_VERSION << 14) | (n))

/* Caller owns the descriptor and file descriptor. Supply a four-word,
 * zero-padded key; return descriptor word count, or zero on miss/error.
 * Only the selected entry is interpreted; malformed data cannot enlarge
 * the caller's SCD_MAX_WORDS buffer. Caller closes fd on all paths. */
unsigned int sixmd_bundle_find(int fd, const sixmd_word *key,
    sixmd_word *words);
#endif
