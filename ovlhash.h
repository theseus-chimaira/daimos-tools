#ifndef OVLHASH_H
#define OVLHASH_H
/* SHA-256 octet stream, explicitly limited to 32-bit arithmetic.
 * DOVL identity only, not authentication. */
#ifdef OVLPACK_NATIVE
typedef unsigned long ovl_word;
#else
#include <stdint.h>
typedef uint64_t ovl_word;
#endif
struct ovlhash {
    unsigned long h[8], bytes_lo, bytes_hi;
    unsigned int used;
    unsigned char block[64];
};
void ovlhash_init(struct ovlhash *s);
void ovlhash_byte(struct ovlhash *s, unsigned int b);
ovl_word ovlhash_identity(struct ovlhash *s);
#endif
