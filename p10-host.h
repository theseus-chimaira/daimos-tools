#ifndef P10_HOST_H
#define P10_HOST_H
/* Host integer widths for the daimos-tools host programs.
 *
 * These programs keep 36-bit PDP-10 words, and values derived from them,
 * in host integers.  They were written for LP64 hosts, where long is 64
 * bits; on ILP32 hosts (ARMv7, i386) long is only 32 bits and the upper
 * bits of a word are lost.  p10_ulong/p10_long are long long, which C99
 * guarantees to be at least 64 bits on every host, so 32- and 64-bit
 * hosts compute with the same widths.  Use %ll... formats for them.
 *
 * A 72-bit target long is never held in one host integer: the tools
 * handle it as two 36-bit words. */
typedef unsigned long long p10_ulong;
typedef long long p10_long;
#endif
