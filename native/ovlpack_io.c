/* DAIMOS word-stream adapter for the shared OVLPACK core.
 * The caller owns descriptors and reports errors. Reuse native DOBJ
 * exact transfers, which handle short reads and writes. */
#include "dobj.h"
#include "ovlpack-core.h"

int ovl_read(ovl_file f, word *dst, unsigned int n)
{
    return nd_read_exact(f, dst, n);
}

int ovl_write(ovl_file f, const word *src, unsigned int n)
{
    return nd_write_exact(f, src, n);
}

int ovl_seek(ovl_file f, word n)
{
    return nd_seek(f, n);
}

int ovl_end(ovl_file f)
{
    word extra;
    return dsys_read_words(f, &extra, 1U) == 0 ? 0 : -1;
}
