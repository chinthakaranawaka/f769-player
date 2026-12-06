/* Force-included when building the Helix MP3 decoder: replaces real/assembly.h with
 * portable GCC versions of its math primitives (GCC turns these into SMULL/CLZ on Cortex-M7). */
#ifndef _ASSEMBLY_H
#define _ASSEMBLY_H

typedef long long Word64;

static inline int MULSHIFT32(int x, int y) { return (int)(((Word64)x * (Word64)y) >> 32); }
static inline int FASTABS(int x) { int s = x >> 31; return (x ^ s) - s; }
static inline int CLZ(int x) { return x ? __builtin_clz((unsigned)x) : 32; }
static inline Word64 MADD64(Word64 sum, int x, int y) { return sum + (Word64)x * (Word64)y; }
static inline Word64 SHL64(Word64 x, int n) { return x << n; }
static inline Word64 SAR64(Word64 x, int n) { return x >> n; }

#endif
