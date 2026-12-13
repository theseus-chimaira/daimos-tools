#ifndef DAIMOS_SIXMD_BUNDLE_V192_H
#define DAIMOS_SIXMD_BUNDLE_V192_H
#include "sixmd-desc-v189.h"

/* One read-only name index, then packed descriptors. No executable binding.
 * Header LH SIXBIT SCB; RH version4/count14. Each sorted entry is a
 * zero-padded 24-character SIXBIT key and a length,,absolute word offset.
 * The file has at most 18-bit length. No resident index or heap allocation. */
#define SCB_MAGIC_V192 0634342UL
#define SCB_VERSION_V192 1U
#define SCB_NAME_WORDS_V192 4U
#define SCB_NAME_CHARS_V192 24U
#define SCB_ENTRY_WORDS_V192 5U
#define SCB_COUNT_MASK_V192 037777U
#define SCB_FILE_MAX_V192 0777777UL
#define SCB_HEADER_V192(n) ((SCB_MAGIC_V192 << 18) | \
    ((unsigned long)SCB_VERSION_V192 << 14) | (n))

/* Caller owns the descriptor and file descriptor. Supply a four-word,
 * zero-padded key; return descriptor word count, or zero on miss/error.
 * Only the selected entry is interpreted; malformed data cannot enlarge
 * the caller's SCD_MAX_WORDS_V189 buffer. Caller closes fd on all paths. */
unsigned int sixmd_bundle_find_v192(int fd, const unsigned long *key,
    unsigned long *words);
#endif
